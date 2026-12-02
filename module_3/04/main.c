#define _DEFAULT_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include <stddef.h>
#include <errno.h>

#include <sys/ipc.h>
#include <sys/shm.h>
#include <sys/sem.h>
#include <sys/types.h>
#include <sys/wait.h>

#define SHM_KEY 0x12345
#define SEM_KEY 0x54321
#define SHM_SIZE 4096

#define MIN_COUNT 1
#define MAX_COUNT 10

#define PRODUCER_DELAY 1
#define CONSUMER_DELAY 2

#ifdef __linux__
union semun {
    int val;
    struct semid_ds *buf;
    unsigned short *array;
};
#endif

typedef struct {
    int finished;
    int ever_consumer;
    int active_consumers;
    int shutdown;
    size_t head;
    size_t tail;
    size_t used;
} SharedData;

typedef struct {
    int count;
    size_t next;
    int values[];
} Block;

static int sem_id = -1;

static void semaphore_lock(void) {
    struct sembuf op = {0, -1, 0};

    while (semop(sem_id, &op, 1) == -1) {
        if (errno != EINTR) {
            perror("semop lock");
            exit(EXIT_FAILURE);
        }
    }
}

static void semaphore_unlock(void) {
    struct sembuf op = {0, 1, 0};

    while (semop(sem_id, &op, 1) == -1) {
        if (errno != EINTR) {
            perror("semop unlock");
            exit(EXIT_FAILURE);
        }
    }
}

static size_t align_size(size_t value) {
    size_t alignment = _Alignof(Block);
    return (value + alignment - 1) / alignment * alignment;
}

static int all_processed(SharedData *shared, char *memory) {
    size_t offset = shared->head;

    while (offset != 0) {
        Block *block = (Block *)(memory + offset);

        if (block->count != 0)
            return 0;

        offset = block->next;
    }

    return 1;
}

static void producer(void) {
    int shm_id = shmget(SHM_KEY, SHM_SIZE, IPC_CREAT | IPC_EXCL | 0600);

    if (shm_id == -1) {
        perror("shmget");
        fprintf(stderr, "Возможно, остались ресурсы от предыдущего запуска.\n");
        exit(EXIT_FAILURE);
    }

    sem_id = semget(SEM_KEY, 1, IPC_CREAT | IPC_EXCL | 0600);

    if (sem_id == -1) {
        perror("semget");
        shmctl(shm_id, IPC_RMID, NULL);
        exit(EXIT_FAILURE);
    }

    union semun arg;
    arg.val = 1;

    if (semctl(sem_id, 0, SETVAL, arg) == -1) {
        perror("semctl");
        shmctl(shm_id, IPC_RMID, NULL);
        semctl(sem_id, 0, IPC_RMID);
        exit(EXIT_FAILURE);
    }

    char *memory = shmat(shm_id, NULL, 0);

    if (memory == (void *)-1) {
        perror("shmat");
        shmctl(shm_id, IPC_RMID, NULL);
        semctl(sem_id, 0, IPC_RMID);
        exit(EXIT_FAILURE);
    }

    SharedData *shared = (SharedData *)memory;
    memset(memory, 0, SHM_SIZE);
    shared->used = align_size(sizeof(SharedData));

    srand((unsigned int)time(NULL) ^ (unsigned int)getpid());

    printf("[Производитель] Запущен. PID: %d\n", getpid());
    printf("[Производитель] Размер памяти: %d байт\n\n", SHM_SIZE);
    fflush(stdout);

    while (1) {
        semaphore_lock();

        size_t count = MIN_COUNT +
            (size_t)(rand() % (MAX_COUNT - MIN_COUNT + 1));

        size_t block_size =
            offsetof(Block, values) + count * sizeof(int);

        size_t offset = align_size(shared->used);

        if (offset + block_size > SHM_SIZE) {
            shared->finished = 1;

            semaphore_unlock();

            printf("[Производитель] Свободная память закончилась.\n");
            break;
        }

        Block *block = (Block *)(memory + offset);

        block->count = (int)count;
        block->next = 0;

        for (size_t i = 0; i < count; i++)
            block->values[i] = rand() % 201 - 100;

        if (shared->tail != 0) {
            Block *previous = (Block *)(memory + shared->tail);
            previous->next = offset;
        } else {
            shared->head = offset;
        }

        shared->tail = offset;
        shared->used = offset + block_size;

        printf("[Производитель] Создан набор: %zu элементов, смещение %zu\n",
               count, offset);
        fflush(stdout);

        semaphore_unlock();

        sleep(PRODUCER_DELAY);
    }

    printf("\n[Производитель] Ожидание обработки всех наборов...\n");

    while (1) {
        semaphore_lock();

        int done = shared->finished &&
                   shared->ever_consumer &&
                   shared->active_consumers == 0 &&
                   all_processed(shared, memory);

        if (done)
            shared->shutdown = 1;

        semaphore_unlock();

        if (done)
            break;

        sleep(1);
    }

    printf("[Производитель] Все наборы обработаны.\n");

    shmdt(memory);

    shmctl(shm_id, IPC_RMID, NULL);
    semctl(sem_id, 0, IPC_RMID);

    printf("[Производитель] Разделяемая память и семафор удалены.\n");
}

static void consumer(void) {
    int shm_id = -1;

    /* Производитель может еще создавать второй IPC-объект. */
    for (int attempt = 0; attempt < 10; attempt++) {
        shm_id = shmget(SHM_KEY, SHM_SIZE, 0600);
        sem_id = semget(SEM_KEY, 1, 0600);

        if (shm_id != -1 && sem_id != -1)
            break;

        sleep(1);
    }

    if (shm_id == -1 || sem_id == -1) {
        perror(shm_id == -1 ? "shmget" : "semget");
        fprintf(stderr, "Не удалось подключиться. Запустите производителя.\n");
        exit(EXIT_FAILURE);
    }

    char *memory = shmat(shm_id, NULL, 0);

    if (memory == (void *)-1) {
        perror("shmat");
        exit(EXIT_FAILURE);
    }

    SharedData *shared = (SharedData *)memory;

    semaphore_lock();

    if (shared->shutdown) {
        semaphore_unlock();
        shmdt(memory);
        printf("[Потребитель %d] Работа уже завершена.\n", getpid());
        return;
    }

    shared->active_consumers++;
    shared->ever_consumer = 1;
    semaphore_unlock();

    printf("[Потребитель %d] Подключён.\n", getpid());
    fflush(stdout);

    while (1) {
        int processed = 0;

        semaphore_lock();

        size_t offset = shared->head;

        while (offset != 0) {
            Block *block = (Block *)(memory + offset);

            if (block->count > 0) {
                int min = block->values[0];
                int max = block->values[0];

                for (int i = 1; i < block->count; i++) {
                    if (block->values[i] < min)
                        min = block->values[i];

                    if (block->values[i] > max)
                        max = block->values[i];
                }

                printf("[Потребитель %d] Набор (%d элементов): ",
                       getpid(), block->count);

                for (int i = 0; i < block->count; i++)
                    printf("%d ", block->values[i]);

                printf("| min = %d, max = %d\n", min, max);
                fflush(stdout);

                block->count = 0;
                processed = 1;
                break;
            }

            offset = block->next;
        }

        int done = shared->shutdown ||
                   (shared->finished && all_processed(shared, memory));

        semaphore_unlock();

        if (done)
            break;

        if (processed)
            sleep(CONSUMER_DELAY);
        else
            sleep(1);
    }

    semaphore_lock();
    shared->active_consumers--;
    semaphore_unlock();

    printf("[Потребитель %d] Все доступные наборы обработаны. Выход.\n",
           getpid());

    shmdt(memory);
}

int main(int argc, char *argv[]) {
    if (argc != 2 ||
        (strcmp(argv[1], "producer") != 0 &&
         strcmp(argv[1], "consumer") != 0)) {

        printf("Использование:\n");
        printf("  %s producer\n", argv[0]);
        printf("  %s consumer\n", argv[0]);

        return EXIT_FAILURE;
    }

    if (strcmp(argv[1], "producer") == 0)
        producer();
    else
        consumer();

    return EXIT_SUCCESS;
}

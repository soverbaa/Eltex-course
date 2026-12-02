#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include <stddef.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <semaphore.h>

#define SHM_NAME "/task5_shared_memory"
#define SEM_NAME "/task5_semaphore"
#define SHM_SIZE 4096

#define MIN_COUNT 1
#define MAX_COUNT 10

#define PRODUCER_DELAY 1
#define CONSUMER_DELAY 2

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

static sem_t *semaphore = SEM_FAILED;

static void semaphore_lock(void) {
    while (sem_wait(semaphore) == -1) {
        if (errno != EINTR) {
            perror("sem_wait");
            exit(EXIT_FAILURE);
        }
    }
}

static void semaphore_unlock(void) {
    if (sem_post(semaphore) == -1) {
        perror("sem_post");
        exit(EXIT_FAILURE);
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
    int fd = shm_open(SHM_NAME, O_CREAT | O_EXCL | O_RDWR, 0600);

    if (fd == -1) {
        perror("shm_open");
        fprintf(stderr, "Возможно, остались ресурсы от предыдущего запуска.\n");
        exit(EXIT_FAILURE);
    }

    if (ftruncate(fd, SHM_SIZE) == -1) {
        perror("ftruncate");
        close(fd);
        shm_unlink(SHM_NAME);
        exit(EXIT_FAILURE);
    }

    char *memory = mmap(NULL, SHM_SIZE, PROT_READ | PROT_WRITE,
                        MAP_SHARED, fd, 0);

    close(fd);

    if (memory == MAP_FAILED) {
        perror("mmap");
        shm_unlink(SHM_NAME);
        exit(EXIT_FAILURE);
    }

    semaphore = sem_open(SEM_NAME, O_CREAT | O_EXCL, 0600, 1);

    if (semaphore == SEM_FAILED) {
        perror("sem_open");
        munmap(memory, SHM_SIZE);
        shm_unlink(SHM_NAME);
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

    munmap(memory, SHM_SIZE);
    shm_unlink(SHM_NAME);

    sem_close(semaphore);
    sem_unlink(SEM_NAME);

    printf("[Производитель] Разделяемая память и семафор удалены.\n");
}

static void consumer(void) {
    int fd = -1;

    /* Имена памяти и семафора появляются не одновременно. */
    for (int attempt = 0; attempt < 10; attempt++) {
        fd = shm_open(SHM_NAME, O_RDWR, 0600);
        semaphore = sem_open(SEM_NAME, 0);

        if (fd != -1 && semaphore != SEM_FAILED)
            break;

        if (fd != -1) {
            close(fd);
            fd = -1;
        }
        if (semaphore != SEM_FAILED) {
            sem_close(semaphore);
            semaphore = SEM_FAILED;
        }

        sleep(1);
    }

    if (fd == -1 || semaphore == SEM_FAILED) {
        perror(fd == -1 ? "shm_open" : "sem_open");
        fprintf(stderr, "Не удалось подключиться. Запустите производителя.\n");
        exit(EXIT_FAILURE);
    }

    char *memory = mmap(NULL, SHM_SIZE, PROT_READ | PROT_WRITE,
                        MAP_SHARED, fd, 0);

    close(fd);

    if (memory == MAP_FAILED) {
        perror("mmap");
        sem_close(semaphore);
        exit(EXIT_FAILURE);
    }

    SharedData *shared = (SharedData *)memory;

    semaphore_lock();

    if (shared->shutdown) {
        semaphore_unlock();
        munmap(memory, SHM_SIZE);
        sem_close(semaphore);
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

    munmap(memory, SHM_SIZE);
    sem_close(semaphore);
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
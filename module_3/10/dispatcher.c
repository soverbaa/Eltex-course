#define _POSIX_C_SOURCE 200809L

#include "common.h"
#include "driver.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <errno.h>
#include <limits.h>
#include <sys/types.h>
#include <sys/wait.h>

// Элемент односвязного списка водителей
typedef struct Driver {
    pid_t pid;
    int command_fd;
    int response_fd;
    struct Driver *next;
} Driver;

static Driver *drivers = NULL;
static volatile sig_atomic_t stopping = 0;

// Обработчик сигналов завершения
static void handle_signal(int sig)
{
    (void)sig;
    stopping = 1;
}

// Поиск водителя по PID
static Driver *find_driver(pid_t pid)
{
    Driver *current = drivers;

    while (current != NULL) {
        if (current->pid == pid)
            return current;

        current = current->next;
    }

    return NULL;
}

// Создание нового процесса водителя
static void create_driver(void)
{
    Driver *driver = malloc(sizeof(*driver));

    if (driver == NULL) {
        perror("malloc");
        return;
    }

    int command_pipe[2];
    int response_pipe[2];

    // Канал передачи команд
    if (pipe(command_pipe) < 0) {
        perror("pipe");
        free(driver);
        return;
    }

    // Канал передачи ответов
    if (pipe(response_pipe) < 0) {
        perror("pipe");
        close(command_pipe[0]);
        close(command_pipe[1]);
        free(driver);
        return;
    }

    pid_t pid = fork();

    if (pid < 0) {
        perror("fork");

        close(command_pipe[0]);
        close(command_pipe[1]);
        close(response_pipe[0]);
        close(response_pipe[1]);

        free(driver);
        return;
    }

    if (pid == 0) {
        // Дочерний процесс читает команды
        // и записывает ответы
        close(command_pipe[1]);
        close(response_pipe[0]);

        // Закрываем унаследованные каналы
        // остальных водителей
        Driver *current = drivers;

        while (current != NULL) {
            close(current->command_fd);
            close(current->response_fd);
            current = current->next;
        }

        // Сигналы завершения обрабатывает диспетчер
        signal(SIGINT, SIG_IGN);
        signal(SIGTERM, SIG_DFL);

        free(driver);

        driver_run(
            command_pipe[0],
            response_pipe[1]
        );

        _exit(EXIT_SUCCESS);
    }

    // Родитель записывает команды
    // и читает ответы
    close(command_pipe[0]);
    close(response_pipe[1]);

    driver->pid = pid;
    driver->command_fd = command_pipe[1];
    driver->response_fd = response_pipe[0];

    // Добавляем водителя в начало списка
    driver->next = drivers;
    drivers = driver;

    printf("Driver created. PID: %d\n", (int)pid);
}

// Передача команды водителю
static int send_command(
    Driver *driver,
    CommandType type,
    int task_timer)
{
    Command command = {
        .type = type,
        .task_timer = task_timer
    };

    ssize_t result;

    do {
        result = write(
            driver->command_fd,
            &command,
            sizeof(command)
        );
    } while (result < 0 && errno == EINTR);

    return result == (ssize_t)sizeof(command)
        ? 0 : -1;
}

// Получение ответа от водителя
static int receive_response(
    Driver *driver,
    Response *response)
{
    ssize_t result;

    do {
        result = read(
            driver->response_fd,
            response,
            sizeof(*response)
        );
    } while (result < 0 && errno == EINTR);

    return result == (ssize_t)sizeof(*response)
        ? 0 : -1;
}

// Вывод состояния водителя
static void print_status(
    pid_t pid,
    const Response *response)
{
    printf("Driver %d: ", (int)pid);

    if (response->status == DRIVER_BUSY) {
        printf("Busy %d\n",
               response->remaining_time);
    } else {
        printf("Available\n");
    }
}

// Назначение задания водителю
static void send_task(pid_t pid, int task_timer)
{
    Driver *driver = find_driver(pid);

    if (driver == NULL) {
        printf("Driver %d not found\n", (int)pid);
        return;
    }

    Response response;

    if (send_command(
            driver,
            CMD_SEND_TASK,
            task_timer) < 0 ||
        receive_response(driver, &response) < 0) {

        fprintf(stderr, "Communication error\n");
        return;
    }

    if (response.type == RESPONSE_BUSY) {
        printf("Error: Busy %d\n",
               response.remaining_time);

    } else if (response.type == RESPONSE_OK) {
        printf("Task assigned to driver %d\n",
               (int)pid);

        print_status(pid, &response);

    } else {
        printf("Failed to assign task\n");
    }
}

// Получение состояния конкретного водителя
static void get_status(pid_t pid)
{
    Driver *driver = find_driver(pid);

    if (driver == NULL) {
        printf("Driver %d not found\n", (int)pid);
        return;
    }

    Response response;

    if (send_command(driver, CMD_GET_STATUS, 0) < 0 ||
        receive_response(driver, &response) < 0) {

        fprintf(stderr, "Communication error\n");
        return;
    }

    if (response.type != RESPONSE_OK) {
        printf("Failed to get driver status\n");
        return;
    }

    print_status(pid, &response);
}

// Получение состояния всех водителей
static void get_drivers(void)
{
    if (drivers == NULL) {
        printf("No drivers created\n");
        return;
    }

    Driver *current = drivers;

    while (current != NULL) {
        get_status(current->pid);
        current = current->next;
    }
}

// Завершение всех дочерних процессов
static void cleanup_drivers(void)
{
    Driver *current = drivers;

    // Отправляем всем водителям команду завершения
    while (current != NULL) {
        send_command(current, CMD_STOP, 0);
        close(current->command_fd);
        current = current->next;
    }

    // Ожидаем завершения процессов
    // и освобождаем память списка
    while (drivers != NULL) {
        Driver *next = drivers->next;

        close(drivers->response_fd);

        while (waitpid(drivers->pid, NULL, 0) < 0) {
            if (errno != EINTR)
                break;
        }

        free(drivers);
        drivers = next;
    }
}

// Вывод доступных команд
static void print_help(void)
{
    printf("Available commands:\n");
    printf("  create_driver\n");
    printf("  send_task <pid> <task_timer>\n");
    printf("  get_status <pid>\n");
    printf("  get_drivers\n");
    printf("  help\n");
    printf("  exit\n");
}

// Проверка положительного целого числа
static int parse_positive(const char *text, int *value)
{
    if (text == NULL)
        return -1;

    char *end;

    errno = 0;
    long number = strtol(text, &end, 10);

    if (errno != 0 || end == text ||
        *end != '\0' || number <= 0 ||
        number > INT_MAX) {

        return -1;
    }

    *value = (int)number;

    return 0;
}

// Обработка команды пользователя
static void process_command(char *line)
{
    char *command = strtok(line, " \t\r\n");

    if (command == NULL)
        return;

    char *arg1 = strtok(NULL, " \t\r\n");
    char *arg2 = strtok(NULL, " \t\r\n");
    char *extra = strtok(NULL, " \t\r\n");

    if (strcmp(command, "create_driver") == 0 &&
        arg1 == NULL) {

        create_driver();

    } else if (strcmp(command, "send_task") == 0) {
        int pid;
        int timer;

        if (parse_positive(arg1, &pid) < 0 ||
            parse_positive(arg2, &timer) < 0 ||
            extra != NULL) {

            printf("Usage: send_task <pid> <task_timer>\n");
            return;
        }

        send_task((pid_t)pid, timer);

    } else if (strcmp(command, "get_status") == 0) {
        int pid;

        if (parse_positive(arg1, &pid) < 0 ||
            arg2 != NULL) {

            printf("Usage: get_status <pid>\n");
            return;
        }

        get_status((pid_t)pid);

    } else if (strcmp(command, "get_drivers") == 0 &&
               arg1 == NULL) {

        get_drivers();

    } else if (strcmp(command, "help") == 0 &&
               arg1 == NULL) {

        print_help();

    } else if (strcmp(command, "exit") == 0 &&
               arg1 == NULL) {

        stopping = 1;

    } else {
        printf("Unknown or invalid command\n");
    }
}

int main(void)
{
    struct sigaction sa = {0};

    sa.sa_handler = handle_signal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;

    if (sigaction(SIGINT, &sa, NULL) < 0 ||
        sigaction(SIGTERM, &sa, NULL) < 0) {

        perror("sigaction");
        return EXIT_FAILURE;
    }

    // Не завершаем диспетчер при записи
    // в канал отключившегося водителя
    signal(SIGPIPE, SIG_IGN);

    printf("Taxi dispatcher started. PID: %d\n",
           (int)getpid());

    print_help();

    char line[256];

    while (!stopping) {
        printf("taxi> ");
        fflush(stdout);

        if (fgets(line, sizeof(line), stdin) == NULL)
            break;

        if (stopping)
            break;

        if (strchr(line, '\n') == NULL && !feof(stdin)) {
            int ch;

            while (!stopping &&
                   (ch = getchar()) != '\n' &&
                   ch != EOF) {
            }

            printf("Command is too long\n");
            continue;
        }

        process_command(line);
    }

    cleanup_drivers();

    printf("\nDispatcher stopped\n");

    return EXIT_SUCCESS;
}
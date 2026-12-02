#define _POSIX_C_SOURCE 200809L

#include "common.h"
#include "driver.h"

#include <stdio.h>
#include <stdint.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>
#include <sys/epoll.h>
#include <sys/timerfd.h>

// Получение оставшегося времени выполнения задания
static int get_remaining_time(int timer_fd)
{
    struct itimerspec timer;

    if (timerfd_gettime(timer_fd, &timer) < 0)
        return -1;

    // Округляем оставшееся время вверх до целых секунд
    return (int)timer.it_value.tv_sec +
           (timer.it_value.tv_nsec > 0);
}

// Запуск одноразового таймера
static int start_timer(int timer_fd, int seconds)
{
    struct itimerspec timer = {0};

    timer.it_value.tv_sec = seconds;

    return timerfd_settime(timer_fd, 0, &timer, NULL);
}

// Регистрация файлового дескриптора в epoll
static int add_event(int epoll_fd, int fd)
{
    struct epoll_event event = {0};

    event.events = EPOLLIN;
    event.data.fd = fd;

    return epoll_ctl(
        epoll_fd,
        EPOLL_CTL_ADD,
        fd,
        &event
    );
}

// Отправка ответа диспетчеру
static int send_response(int fd, const Response *response)
{
    ssize_t result;

    do {
        result = write(fd, response, sizeof(*response));
    } while (result < 0 && errno == EINTR);

    return result == (ssize_t)sizeof(*response) ? 0 : -1;
}

// Основная функция процесса водителя
void driver_run(int command_fd, int response_fd)
{
    // Создаём таймер на основе монотонных часов
    int timer_fd = timerfd_create(
        CLOCK_MONOTONIC,
        TFD_CLOEXEC | TFD_NONBLOCK
    );

    if (timer_fd < 0) {
        perror("timerfd_create");
        goto cleanup_pipes;
    }

    // Создаём экземпляр epoll
    int epoll_fd = epoll_create1(EPOLL_CLOEXEC);

    if (epoll_fd < 0) {
        perror("epoll_create1");
        goto cleanup_timer;
    }

    // Ожидаем команды диспетчера и события таймера
    if (add_event(epoll_fd, command_fd) < 0 ||
        add_event(epoll_fd, timer_fd) < 0) {

        perror("epoll_ctl");
        goto cleanup_epoll;
    }

    int running = 1;

    struct epoll_event events[2];

    while (running) {
        int count = epoll_wait(
            epoll_fd,
            events,
            2,
            -1
        );

        if (count < 0) {
            if (errno == EINTR)
                continue;

            perror("epoll_wait");
            break;
        }

        for (int i = 0; i < count && running; i++) {

            // Истечение времени выполнения задания
            if (events[i].data.fd == timer_fd) {
                uint64_t expirations;

                ssize_t result = read(
                    timer_fd,
                    &expirations,
                    sizeof(expirations)
                );

                if (result < 0 &&
                    errno != EAGAIN &&
                    errno != EINTR) {

                    perror("read timer");
                    running = 0;
                }

                continue;
            }

            // Получение команды диспетчера
            if (events[i].data.fd == command_fd) {
                Command command;

                ssize_t result = read(
                    command_fd,
                    &command,
                    sizeof(command)
                );

                if (result < 0 && errno == EINTR)
                    continue;

                // Закрытие канала или ошибка чтения
                if (result != (ssize_t)sizeof(command)) {
                    running = 0;
                    break;
                }

                if (command.type == CMD_STOP) {
                    running = 0;
                    break;
                }

                Response response = {0};

                int remaining = get_remaining_time(timer_fd);

                if (remaining < 0) {
                    response.type = RESPONSE_ERROR;
                } else {
                    response.type = RESPONSE_OK;

                    response.status = remaining > 0
                        ? DRIVER_BUSY
                        : DRIVER_AVAILABLE;

                    response.remaining_time = remaining;

                    switch (command.type) {

                        case CMD_SEND_TASK:

                            // Занятый водитель не принимает
                            // новое задание
                            if (remaining > 0) {
                                response.type = RESPONSE_BUSY;
                                break;
                            }

                            if (command.task_timer <= 0 ||
                                start_timer(
                                    timer_fd,
                                    command.task_timer
                                ) < 0) {

                                response.type = RESPONSE_ERROR;
                                break;
                            }

                            response.status = DRIVER_BUSY;
                            response.remaining_time =
                                command.task_timer;

                            break;

                        case CMD_GET_STATUS:
                            // Текущее состояние уже записано
                            // в структуру response
                            break;

                        default:
                            response.type = RESPONSE_ERROR;
                            break;
                    }
                }

                if (send_response(response_fd, &response) < 0) {
                    running = 0;
                    break;
                }
            }
        }
    }

cleanup_epoll:
    close(epoll_fd);

cleanup_timer:
    close(timer_fd);

cleanup_pipes:
    close(command_fd);
    close(response_fd);
}
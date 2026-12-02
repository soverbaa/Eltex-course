#ifndef COMMON_H
#define COMMON_H

// Команды, передаваемые водителю
typedef enum {
    CMD_SEND_TASK = 1,
    CMD_GET_STATUS,
    CMD_STOP
} CommandType;

// Состояния водителя
typedef enum {
    DRIVER_AVAILABLE = 0,
    DRIVER_BUSY
} DriverStatus;

// Результаты выполнения команды
typedef enum {
    RESPONSE_OK = 0,
    RESPONSE_BUSY,
    RESPONSE_ERROR
} ResponseType;

// Сообщение от диспетчера водителю
typedef struct {
    CommandType type;
    int task_timer;
} Command;

// Ответ водителя диспетчеру
typedef struct {
    ResponseType type;
    DriverStatus status;
    int remaining_time;
} Response;

#endif
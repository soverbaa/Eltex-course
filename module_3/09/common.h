#ifndef COMMON_H
#define COMMON_H

#include <stdint.h>
#include <stddef.h>
#include <sys/types.h>
#include <netinet/in.h>

#define SERVER_PORT 50000
#define MAX_MESSAGE 1024
#define BUFFER_SIZE 65536

// Типы сообщений прикладного протокола
typedef enum {
    MSG_DATA = 1,
    MSG_CLOSE = 2,
    MSG_REPLY = 3
} MessageType;

// Данные, извлечённые из принятого UDP-пакета
typedef struct {
    struct in_addr source_ip;
    struct in_addr destination_ip;

    uint16_t source_port;
    uint16_t destination_port;

    uint8_t type;
    char text[MAX_MESSAGE];
} Packet;

// Создание RAW-сокета для работы с UDP
int create_raw_socket(void);

// Формирование и отправка UDP-сегмента
int send_packet(
    int sock,
    struct in_addr destination_ip,
    uint16_t source_port,
    uint16_t destination_port,
    uint8_t type,
    const char *text
);

// Получение и разбор UDP-пакета
int receive_packet(int sock, Packet *packet);

#endif
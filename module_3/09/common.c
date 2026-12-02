#define _POSIX_C_SOURCE 200809L

#include "common.h"

#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <linux/ip.h>
#include <linux/udp.h>
#include <sys/socket.h>

// Создание RAW-сокета для работы с UDP
int create_raw_socket(void)
{
    return socket(AF_INET, SOCK_RAW, IPPROTO_UDP);
}

// Формирование и отправка UDP-сегмента
int send_packet(
    int sock,
    struct in_addr destination_ip,
    uint16_t source_port,
    uint16_t destination_port,
    uint8_t type,
    const char *text)
{
    unsigned char buffer[
        sizeof(struct udphdr) + 1 + MAX_MESSAGE
    ];

    size_t text_length = strlen(text);

    if (text_length >= MAX_MESSAGE) {
        errno = EMSGSIZE;
        return -1;
    }

    size_t packet_length =
        sizeof(struct udphdr) + 1 + text_length;

    // Формируем UDP-заголовок
    struct udphdr udp = {0};

    udp.source = htons(source_port);
    udp.dest = htons(destination_port);
    udp.len = htons((uint16_t)packet_length);
    udp.check = 0;

    memcpy(buffer, &udp, sizeof(udp));

    // Первый байт полезной нагрузки — тип сообщения
    buffer[sizeof(udp)] = type;

    // После типа располагается текст сообщения
    memcpy(
        buffer + sizeof(udp) + 1,
        text,
        text_length
    );

    struct sockaddr_in destination = {0};

    destination.sin_family = AF_INET;
    destination.sin_addr = destination_ip;

    ssize_t sent = sendto(
        sock,
        buffer,
        packet_length,
        0,
        (struct sockaddr *)&destination,
        sizeof(destination)
    );

    return sent == (ssize_t)packet_length ? 0 : -1;
}

// Получение и разбор UDP-пакета
int receive_packet(int sock, Packet *packet)
{
    unsigned char buffer[BUFFER_SIZE];

    ssize_t length = recvfrom(
        sock,
        buffer,
        sizeof(buffer),
        0,
        NULL,
        NULL
    );

    if (length < 0)
        return -1;

    // Проверяем наличие IPv4-заголовка
    if ((size_t)length < sizeof(struct iphdr))
        return 0;

    struct iphdr ip;
    memcpy(&ip, buffer, sizeof(ip));

    if (ip.version != 4 || ip.ihl < 5 ||
        ip.protocol != IPPROTO_UDP)
        return 0;

    // Определяем фактическую длину IP-заголовка
    size_t ip_header_size = ip.ihl * 4;

    size_t ip_length = ntohs(ip.tot_len);

    if (ip_length > (size_t)length ||
        ip_length < ip_header_size +
                    sizeof(struct udphdr) + 1)
        return 0;

    // Извлекаем UDP-заголовок
    struct udphdr udp;

    memcpy(
        &udp,
        buffer + ip_header_size,
        sizeof(udp)
    );

    size_t udp_length = ntohs(udp.len);

    if (udp_length < sizeof(udp) + 1 ||
        udp_length > ip_length - ip_header_size)
        return 0;

    size_t payload_offset =
        ip_header_size + sizeof(udp);

    size_t text_length =
        udp_length - sizeof(udp) - 1;

    if (text_length >= MAX_MESSAGE)
        return 0;

    // Сохраняем адреса и порты отправителя и получателя
    packet->source_ip.s_addr = ip.saddr;
    packet->destination_ip.s_addr = ip.daddr;

    packet->source_port = ntohs(udp.source);
    packet->destination_port = ntohs(udp.dest);

    // Извлекаем тип сообщения
    packet->type = buffer[payload_offset];

    if (packet->type != MSG_DATA &&
        packet->type != MSG_CLOSE &&
        packet->type != MSG_REPLY)
        return 0;

    // Извлекаем текст сообщения
    memcpy(
        packet->text,
        buffer + payload_offset + 1,
        text_length
    );

    packet->text[text_length] = '\0';

    return 1;
}
#define _POSIX_C_SOURCE 200809L

#include "common.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <errno.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <sys/time.h>

// Элемент односвязного списка клиентов
typedef struct Client {
    struct in_addr ip;
    uint16_t port;
    unsigned long count;
    struct Client *next;
} Client;

static Client *clients = NULL;
static volatile sig_atomic_t stopping = 0;

// Обработчик сигналов завершения
static void handle_signal(int sig)
{
    (void)sig;
    stopping = 1;
}

// Поиск клиента по IP-адресу и порту
static Client *find_client(
    struct in_addr ip,
    uint16_t port)
{
    Client *current = clients;

    while (current != NULL) {
        if (current->ip.s_addr == ip.s_addr &&
            current->port == port) {
            return current;
        }

        current = current->next;
    }

    return NULL;
}

// Добавление нового клиента в начало списка
static Client *add_client(
    struct in_addr ip,
    uint16_t port)
{
    Client *client = malloc(sizeof(*client));

    if (client == NULL)
        return NULL;

    client->ip = ip;
    client->port = port;
    client->count = 0;

    client->next = clients;
    clients = client;

    printf("[CONNECT] %s:%u\n",
           inet_ntoa(ip), (unsigned)port);

    return client;
}

// Удаление клиента при получении MSG_CLOSE
static void remove_client(
    struct in_addr ip,
    uint16_t port)
{
    Client **current = &clients;

    while (*current != NULL) {
        Client *client = *current;

        if (client->ip.s_addr == ip.s_addr &&
            client->port == port) {

            *current = client->next;

            printf("[DISCONNECT] %s:%u, messages: %lu\n",
                   inet_ntoa(ip),
                   (unsigned)port,
                   client->count);

            free(client);
            return;
        }

        current = &client->next;
    }
}

// Освобождение всего списка клиентов
static void free_clients(void)
{
    while (clients != NULL) {
        Client *next = clients->next;

        free(clients);
        clients = next;
    }
}

// Обработка принятого сообщения
static void process_packet(
    int sock,
    const Packet *packet)
{
    // Игнорируем пакеты, адресованные другим портам
    if (packet->destination_port != SERVER_PORT)
        return;

    // При закрытии клиента удаляем его из списка
    if (packet->type == MSG_CLOSE) {
        remove_client(
            packet->source_ip,
            packet->source_port
        );

        return;
    }

    if (packet->type != MSG_DATA)
        return;

    // Ищем существующего клиента
    Client *client = find_client(
        packet->source_ip,
        packet->source_port
    );

    // Если клиент новый, добавляем его в список
    if (client == NULL) {
        client = add_client(
            packet->source_ip,
            packet->source_port
        );

        if (client == NULL) {
            perror("malloc");
            return;
        }
    }

    char reply[MAX_MESSAGE];

    // Формируем ответ с порядковым номером
    int length = snprintf(
        reply,
        sizeof(reply),
        "%s %lu",
        packet->text,
        client->count + 1
    );

    if (length < 0 ||
        (size_t)length >= sizeof(reply)) {
        fprintf(stderr, "Message is too long\n");
        return;
    }

    client->count++;

    printf("[RECV] %s:%u -> \"%s\"\n",
           inet_ntoa(packet->source_ip),
           (unsigned)packet->source_port,
           packet->text);

    // Отправляем ответ клиенту
    if (send_packet(
            sock,
            packet->source_ip,
            SERVER_PORT,
            packet->source_port,
            MSG_REPLY,
            reply) < 0) {

        perror("send_packet");
        return;
    }

    printf("[SEND] \"%s\"\n", reply);
}

int main(void)
{
    // Настраиваем обработку SIGINT и SIGTERM
    struct sigaction sa = {0};

    sa.sa_handler = handle_signal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;

    if (sigaction(SIGINT, &sa, NULL) < 0 ||
        sigaction(SIGTERM, &sa, NULL) < 0) {
        perror("sigaction");
        return EXIT_FAILURE;
    }

    int sock = create_raw_socket();

    if (sock < 0) {
        perror("socket");
        return EXIT_FAILURE;
    }

    // Периодически возвращаемся из recvfrom,
    // чтобы проверять флаг завершения
    struct timeval timeout = {
        .tv_sec = 1,
        .tv_usec = 0
    };

    if (setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO,
                   &timeout, sizeof(timeout)) < 0) {
        perror("setsockopt");
        close(sock);
        return EXIT_FAILURE;
    }

    printf("Echo server started. Port: %d\n",
           SERVER_PORT);

    while (!stopping) {
        Packet packet;

        int result = receive_packet(sock, &packet);

        if (result < 0) {
            if (errno == EINTR ||
                errno == EAGAIN ||
                errno == EWOULDBLOCK)
                continue;

            perror("receive_packet");
            break;
        }

        if (result == 1 && !stopping)
            process_packet(sock, &packet);
    }

    free_clients();
    close(sock);

    printf("\nServer stopped\n");

    return EXIT_SUCCESS;
}
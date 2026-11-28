#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <errno.h>
#include <signal.h>
#include <poll.h>
#include <fcntl.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <netinet/in.h>

#define PORT 50001
#define MAX_CLIENTS 20
#define BUFFER_SIZE 4096
#define NAME_SIZE 32
#define FILE_NAME_SIZE 256
#define MAX_FILE_SIZE (100U * 1024U * 1024U)

enum {
    TYPE_JOIN = 1,
    TYPE_LEAVE,
    TYPE_TEXT,
    TYPE_FILE
};

typedef struct {
    uint32_t type;
    uint32_t size;
    char name[NAME_SIZE];
    char filename[FILE_NAME_SIZE];
} Header;

typedef struct OutPacket {
    unsigned char *bytes;
    size_t size;
    size_t sent;
    struct OutPacket *next;
} OutPacket;

typedef struct {
    int fd;
    char name[NAME_SIZE];

    unsigned char header_buffer[sizeof(Header)];
    size_t header_received;
    Header header;

    unsigned char *data;
    size_t received;
    size_t expected;

    OutPacket *out_head;
    OutPacket *out_tail;
} Client;

static Client clients[MAX_CLIENTS];
static volatile sig_atomic_t running = 1;

static void stop_server(int signal_number) {
    (void)signal_number;
    running = 0;
}

static void free_output_queue(Client *client) {
    OutPacket *packet = client->out_head;

    while (packet) {
        OutPacket *next = packet->next;
        free(packet->bytes);
        free(packet);
        packet = next;
    }

    client->out_head = NULL;
    client->out_tail = NULL;
}

static void drop_client(int index) {
    Client *client = &clients[index];

    if (client->fd < 0)
        return;

    close(client->fd);
    free(client->data);
    free_output_queue(client);
    memset(client, 0, sizeof(*client));
    client->fd = -1;
}

/* Добавляет пакет в очередь исходящих данных клиента. */
static int queue_packet(int index, const Header *header,
                        const void *data) {
    Client *client = &clients[index];
    uint32_t payload_size = ntohl(header->size);
    size_t packet_size = sizeof(*header) + (size_t)payload_size;

    OutPacket *packet = malloc(sizeof(*packet));
    if (!packet)
        return -1;

    packet->bytes = malloc(packet_size);
    if (!packet->bytes) {
        free(packet);
        return -1;
    }

    memcpy(packet->bytes, header, sizeof(*header));
    if (payload_size > 0)
        memcpy(packet->bytes + sizeof(*header), data, payload_size);

    packet->size = packet_size;
    packet->sent = 0;
    packet->next = NULL;

    if (client->out_tail)
        client->out_tail->next = packet;
    else
        client->out_head = packet;

    client->out_tail = packet;
    return 0;
}

/* Ставит пакет в очередь всем клиентам, кроме except_fd. */
static void broadcast_packet(const Header *header,
                             const void *data, int except_fd) {
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (clients[i].fd >= 0 && clients[i].fd != except_fd) {
            if (queue_packet(i, header, data) < 0) {
                fprintf(stderr,
                        "[Сервер] Не удалось поставить пакет в очередь для %s\n",
                        clients[i].name);
                drop_client(i);
            }
        }
    }
}

/* Отправляет накопленные данные, не блокируя сервер. */
static int flush_client(int index) {
    Client *client = &clients[index];

    while (client->out_head) {
        OutPacket *packet = client->out_head;
        ssize_t sent = send(client->fd,
                            packet->bytes + packet->sent,
                            packet->size - packet->sent,
                            MSG_NOSIGNAL);

        if (sent < 0) {
            if (errno == EINTR)
                continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK)
                return 0;
            return -1;
        }

        if (sent == 0)
            return -1;

        packet->sent += (size_t)sent;
        if (packet->sent == packet->size) {
            client->out_head = packet->next;
            if (!client->out_head)
                client->out_tail = NULL;
            free(packet->bytes);
            free(packet);
        }
    }

    return 0;
}

static int add_client(int fd) {
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (clients[i].fd < 0) {
            clients[i].fd = fd;
            return i;
        }
    }
    return -1;
}

static void remove_client(int index) {
    Client *client = &clients[index];

    if (client->fd < 0)
        return;

    if (client->name[0] != '\0') {
        Header leave = {0};
        leave.type = htonl(TYPE_LEAVE);
        strncpy(leave.name, client->name, NAME_SIZE - 1);

        printf("[Сервер] Клиент %s отключился.\n", client->name);
        broadcast_packet(&leave, NULL, client->fd);
    }

    drop_client(index);
}

static int process_packet(int index) {
    Client *client = &clients[index];
    uint32_t type = ntohl(client->header.type);
    uint32_t size = ntohl(client->header.size);

    if (type == TYPE_JOIN) {
        if (client->name[0] != '\0' || size != 0 ||
            client->header.name[0] == '\0')
            return -1;

        memcpy(client->name, client->header.name, NAME_SIZE);
        client->name[NAME_SIZE - 1] = '\0';

        printf("[Сервер] Подключился клиент %s.\n", client->name);

        Header join = {0};
        join.type = htonl(TYPE_JOIN);
        strncpy(join.name, client->name, NAME_SIZE - 1);
        broadcast_packet(&join, NULL, client->fd);
        return 0;
    }

    /* До JOIN клиент не имеет права отправлять сообщения и файлы. */
    if (client->name[0] == '\0')
        return -1;

    /* Клиентское отключение выполняется закрытием TCP-соединения. */
    if (type == TYPE_LEAVE)
        return -1;

    Header outgoing = client->header;
    memset(outgoing.name, 0, sizeof(outgoing.name));
    strncpy(outgoing.name, client->name, NAME_SIZE - 1);

    if (type == TYPE_TEXT) {
        printf("[%s]: %.*s\n", client->name, (int)size,
               client->data ? (const char *)client->data : "");
    } else if (type == TYPE_FILE) {
        printf("[Сервер] Получен файл %s от %s (%u байт).\n",
               outgoing.filename, client->name, size);
    } else {
        return -1;
    }

    /* Пакет рассылается всем, в том числе отправителю. */
    broadcast_packet(&outgoing, client->data, -1);
    return 0;
}

/* За один вызов выполняется не более одного recv(). */
static int handle_client(int index) {
    Client *client = &clients[index];

    if (client->header_received < sizeof(Header)) {
        ssize_t n = recv(client->fd,
                         client->header_buffer + client->header_received,
                         sizeof(Header) - client->header_received, 0);

        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)
                return 0;
            return -1;
        }
        if (n == 0)
            return -1;

        client->header_received += (size_t)n;
        if (client->header_received < sizeof(Header))
            return 0;

        memcpy(&client->header, client->header_buffer, sizeof(Header));
        uint32_t type = ntohl(client->header.type);
        client->expected = ntohl(client->header.size);

        client->header.name[NAME_SIZE - 1] = '\0';
        client->header.filename[FILE_NAME_SIZE - 1] = '\0';

        if (type < TYPE_JOIN || type > TYPE_FILE ||
            client->expected > MAX_FILE_SIZE)
            return -1;

        if ((type == TYPE_JOIN || type == TYPE_LEAVE) &&
            client->expected != 0)
            return -1;

        if (type == TYPE_TEXT && client->expected > BUFFER_SIZE)
            return -1;

        client->received = 0;
        free(client->data);
        client->data = NULL;

        if (client->expected > 0) {
            client->data = malloc(client->expected);
            if (!client->data)
                return -1;
            /* Ждём следующего события poll для чтения тела пакета. */
            return 0;
        }

        if (process_packet(index) < 0)
            return -1;

        client->header_received = 0;
        client->expected = 0;
        return 0;
    }

    if (client->received < client->expected) {
        ssize_t n = recv(client->fd,
                         client->data + client->received,
                         client->expected - client->received, 0);

        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)
                return 0;
            return -1;
        }
        if (n == 0)
            return -1;

        client->received += (size_t)n;
        if (client->received < client->expected)
            return 0;
    }

    if (process_packet(index) < 0)
        return -1;

    free(client->data);
    client->data = NULL;
    client->header_received = 0;
    client->received = 0;
    client->expected = 0;
    return 0;
}

int main(void) {
    struct sigaction action;
    memset(&action, 0, sizeof(action));
    action.sa_handler = stop_server;
    sigemptyset(&action.sa_mask);
    sigaction(SIGINT, &action, NULL);
    sigaction(SIGTERM, &action, NULL);

    for (int i = 0; i < MAX_CLIENTS; i++)
        clients[i].fd = -1;

    int server_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (server_fd < 0) {
        perror("socket");
        return EXIT_FAILURE;
    }

    int option = 1;
    if (setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR,
                   &option, sizeof(option)) < 0) {
        perror("setsockopt");
        close(server_fd);
        return EXIT_FAILURE;
    }

    struct sockaddr_in address = {0};
    address.sin_family = AF_INET;
    address.sin_port = htons(PORT);
    address.sin_addr.s_addr = htonl(INADDR_ANY);

    if (bind(server_fd, (struct sockaddr *)&address, sizeof(address)) < 0) {
        perror("bind");
        close(server_fd);
        return EXIT_FAILURE;
    }

    if (listen(server_fd, MAX_CLIENTS) < 0) {
        perror("listen");
        close(server_fd);
        return EXIT_FAILURE;
    }

    printf("[Сервер] Ожидание подключений на порту %d...\n", PORT);

    struct pollfd poll_fds[MAX_CLIENTS + 1];

    while (running) {
        poll_fds[0].fd = server_fd;
        poll_fds[0].events = POLLIN;
        poll_fds[0].revents = 0;

        for (int i = 0; i < MAX_CLIENTS; i++) {
            poll_fds[i + 1].fd = clients[i].fd;
            poll_fds[i + 1].events = POLLIN;
            if (clients[i].fd >= 0 && clients[i].out_head)
                poll_fds[i + 1].events |= POLLOUT;
            poll_fds[i + 1].revents = 0;
        }

        int result = poll(poll_fds, MAX_CLIENTS + 1, 1000);
        if (result < 0) {
            if (errno == EINTR)
                continue;
            perror("poll");
            break;
        }
        if (result == 0)
            continue;

        if (poll_fds[0].revents & POLLIN) {
            int client_fd = accept(server_fd, NULL, NULL);
            if (client_fd >= 0) {
                int flags = fcntl(client_fd, F_GETFL, 0);
                if (flags < 0 || fcntl(client_fd, F_SETFL, flags | O_NONBLOCK) < 0) {
                    perror("fcntl");
                    close(client_fd);
                } else if (add_client(client_fd) < 0) {
                    printf("[Сервер] Достигнут лимит клиентов.\n");
                    close(client_fd);
                } else {
                    printf("[Сервер] Новое TCP-подключение.\n");
                }
            } else if (errno != EINTR) {
                perror("accept");
            }
        }

        for (int i = 0; i < MAX_CLIENTS; i++) {
            short events = poll_fds[i + 1].revents;
            if (clients[i].fd < 0 || events == 0)
                continue;

            if (events & (POLLERR | POLLNVAL)) {
                remove_client(i);
                continue;
            }

            /* При POLLHUP тоже читаем: в сокете могут оставаться данные. */
            if (events & (POLLIN | POLLHUP)) {
                if (handle_client(i) < 0) {
                    remove_client(i);
                    continue;
                }
            }

            if (clients[i].fd >= 0 && (events & POLLOUT)) {
                if (flush_client(i) < 0)
                    remove_client(i);
            }
        }
    }

    for (int i = 0; i < MAX_CLIENTS; i++)
        remove_client(i);

    close(server_fd);
    printf("[Сервер] Завершение работы.\n");
    return EXIT_SUCCESS;
}

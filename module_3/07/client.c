#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <errno.h>
#include <signal.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <arpa/inet.h>
#include <netinet/in.h>

#define PORT 50001
#define SERVER_IP "127.0.0.1"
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

static int sock = -1;
static volatile sig_atomic_t running = 1;
static char username[NAME_SIZE];

/* Состояние поэтапного приёма TCP-пакета. */
static Header incoming_header;
static unsigned char header_buffer[sizeof(Header)];
static size_t header_received = 0;
static unsigned char *incoming_data = NULL;
static uint32_t incoming_size = 0;
static size_t data_received = 0;

static void stop_client(int signal_number) {
    (void)signal_number;
    running = 0;
}

static int send_all(int fd, const void *data, size_t size) {
    const unsigned char *ptr = data;

    while (size > 0) {
        ssize_t sent = send(fd, ptr, size, MSG_NOSIGNAL);
        if (sent < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        if (sent == 0)
            return -1;

        ptr += sent;
        size -= (size_t)sent;
    }
    return 0;
}

static void process_packet(const Header *header,
                           const unsigned char *data,
                           uint32_t size) {
    uint32_t type = ntohl(header->type);

    if (type == TYPE_JOIN) {
        printf("[Система] %s подключился к чату.\n", header->name);
    } else if (type == TYPE_LEAVE) {
        printf("[Система] %s покинул чат.\n", header->name);
    } else if (type == TYPE_TEXT) {
        printf("[%s]: %.*s\n", header->name, (int)size,
               data ? (const char *)data : "");
    } else if (type == TYPE_FILE) {
        char safe_name[FILE_NAME_SIZE];
        const char *filename = strrchr(header->filename, '/');
        filename = filename ? filename + 1 : header->filename;

        if (filename[0] == '\0') {
            printf("[Система] Получено некорректное имя файла.\n");
            fflush(stdout);
            return;
        }

        snprintf(safe_name, sizeof(safe_name), "received_%.246s", filename);
        FILE *file = fopen(safe_name, "wb");
        if (!file) {
            perror("fopen");
            fflush(stdout);
            return;
        }

        int write_ok = (size == 0 || fwrite(data, 1, size, file) == size);
        int close_ok = (fclose(file) == 0);

        if (!write_ok || !close_ok) {
            printf("[Система] Ошибка записи файла %s.\n", safe_name);
        } else {
            printf("[Система] Получен файл от %s: %s (%u байт).\n",
                   header->name, safe_name, size);
        }
    }

    fflush(stdout);
}

/* За один вызов выполняется не более одного recv(). */
static int receive_packet(void) {
    if (header_received < sizeof(Header)) {
        ssize_t received = recv(sock,
                                header_buffer + header_received,
                                sizeof(Header) - header_received, 0);

        if (received < 0) {
            if (errno == EINTR)
                return 0;
            return -1;
        }
        if (received == 0)
            return -1;

        header_received += (size_t)received;
        if (header_received < sizeof(Header))
            return 0;

        memcpy(&incoming_header, header_buffer, sizeof(incoming_header));

        uint32_t type = ntohl(incoming_header.type);
        incoming_size = ntohl(incoming_header.size);
        incoming_header.name[NAME_SIZE - 1] = '\0';
        incoming_header.filename[FILE_NAME_SIZE - 1] = '\0';

        if (type < TYPE_JOIN || type > TYPE_FILE ||
            incoming_size > MAX_FILE_SIZE ||
            ((type == TYPE_JOIN || type == TYPE_LEAVE) && incoming_size != 0) ||
            (type == TYPE_TEXT && incoming_size > BUFFER_SIZE) ||
            (type == TYPE_FILE && incoming_header.filename[0] == '\0')) {
            return -1;
        }

        data_received = 0;
        free(incoming_data);
        incoming_data = NULL;

        if (incoming_size > 0) {
            incoming_data = malloc(incoming_size);
            if (!incoming_data) {
                perror("malloc");
                return -1;
            }
            /* Не читаем тело в этом же вызове: возвращаемся к select(). */
            return 0;
        }

        process_packet(&incoming_header, NULL, 0);
        header_received = 0;
        incoming_size = 0;
        return 0;
    }

    if (data_received < incoming_size) {
        ssize_t received = recv(sock,
                                incoming_data + data_received,
                                incoming_size - data_received, 0);

        if (received < 0) {
            if (errno == EINTR)
                return 0;
            return -1;
        }
        if (received == 0)
            return -1;

        data_received += (size_t)received;
        if (data_received < incoming_size)
            return 0;
    }

    process_packet(&incoming_header, incoming_data, incoming_size);
    free(incoming_data);
    incoming_data = NULL;
    header_received = 0;
    data_received = 0;
    incoming_size = 0;
    return 0;
}

static int send_packet(const Header *header, const void *data) {
    if (send_all(sock, header, sizeof(*header)) < 0)
        return -1;

    uint32_t size = ntohl(header->size);
    if (size > 0 && send_all(sock, data, size) < 0)
        return -1;
    return 0;
}

static void send_text(const char *text) {
    size_t length = strlen(text);
    if (length > BUFFER_SIZE) {
        printf("Сообщение слишком длинное (максимум %d байт).\n", BUFFER_SIZE);
        return;
    }

    Header header = {0};
    header.type = htonl(TYPE_TEXT);
    header.size = htonl((uint32_t)length);
    strncpy(header.name, username, NAME_SIZE - 1);

    if (send_packet(&header, text) < 0) {
        perror("send");
        running = 0;
    }
}

static void send_file(const char *path) {
    FILE *file = fopen(path, "rb");
    if (!file) {
        perror("fopen");
        return;
    }

    if (fseek(file, 0, SEEK_END) != 0) {
        perror("fseek");
        fclose(file);
        return;
    }

    long file_size = ftell(file);
    if (file_size < 0 || (unsigned long)file_size > MAX_FILE_SIZE) {
        printf("Недопустимый размер файла.\n");
        fclose(file);
        return;
    }

    if (fseek(file, 0, SEEK_SET) != 0) {
        perror("fseek");
        fclose(file);
        return;
    }

    size_t size = (size_t)file_size;
    unsigned char *data = NULL;

    if (size > 0) {
        data = malloc(size);
        if (!data) {
            perror("malloc");
            fclose(file);
            return;
        }

        if (fread(data, 1, size, file) != size) {
            printf("Ошибка чтения файла.\n");
            free(data);
            fclose(file);
            return;
        }
    }

    if (fclose(file) != 0) {
        perror("fclose");
        free(data);
        return;
    }

    const char *filename = strrchr(path, '/');
    filename = filename ? filename + 1 : path;

    if (filename[0] == '\0' || strlen(filename) >= FILE_NAME_SIZE) {
        printf("Некорректное или слишком длинное имя файла.\n");
        free(data);
        return;
    }

    Header header = {0};
    header.type = htonl(TYPE_FILE);
    header.size = htonl((uint32_t)size);
    strncpy(header.name, username, NAME_SIZE - 1);
    strncpy(header.filename, filename, FILE_NAME_SIZE - 1);

    if (send_packet(&header, data) < 0) {
        perror("send file");
        running = 0;
    } else {
        printf("[Система] Файл %s отправлен (%zu байт).\n", filename, size);
    }

    free(data);
}

int main(int argc, char *argv[]) {
    if (argc != 2 || strlen(argv[1]) == 0 || strlen(argv[1]) >= NAME_SIZE) {
        fprintf(stderr, "Использование: %s <имя>\n", argv[0]);
        return EXIT_FAILURE;
    }

    strcpy(username, argv[1]);

    struct sigaction action;
    memset(&action, 0, sizeof(action));
    action.sa_handler = stop_client;
    sigemptyset(&action.sa_mask);
    sigaction(SIGINT, &action, NULL);
    sigaction(SIGTERM, &action, NULL);

    sock = socket(AF_INET, SOCK_STREAM, 0);
    if (sock < 0) {
        perror("socket");
        return EXIT_FAILURE;
    }

    struct sockaddr_in server = {0};
    server.sin_family = AF_INET;
    server.sin_port = htons(PORT);

    if (inet_pton(AF_INET, SERVER_IP, &server.sin_addr) != 1) {
        fprintf(stderr, "Некорректный адрес сервера: %s\n", SERVER_IP);
        close(sock);
        return EXIT_FAILURE;
    }

    if (connect(sock, (struct sockaddr *)&server, sizeof(server)) < 0) {
        perror("connect");
        close(sock);
        return EXIT_FAILURE;
    }

    Header join_header = {0};
    join_header.type = htonl(TYPE_JOIN);
    strncpy(join_header.name, username, NAME_SIZE - 1);

    if (send_packet(&join_header, NULL) < 0) {
        perror("send join");
        close(sock);
        return EXIT_FAILURE;
    }

    printf("Вы подключились к чату как %s.\n", username);
    printf("Введите сообщение для отправки.\n");
    printf("/file <путь> — отправить файл.\n");
    printf("/exit — выйти из чата.\n\n");

    while (running) {
        fd_set readfds;
        FD_ZERO(&readfds);
        FD_SET(sock, &readfds);
        FD_SET(STDIN_FILENO, &readfds);

        int max_fd = sock > STDIN_FILENO ? sock : STDIN_FILENO;
        int result = select(max_fd + 1, &readfds, NULL, NULL, NULL);

        if (result < 0) {
            if (errno == EINTR)
                continue;
            perror("select");
            break;
        }

        if (FD_ISSET(sock, &readfds)) {
            if (receive_packet() < 0) {
                printf("[Система] Соединение с сервером потеряно.\n");
                break;
            }
        }

        if (FD_ISSET(STDIN_FILENO, &readfds)) {
            char input[BUFFER_SIZE + 2];
            if (!fgets(input, sizeof(input), stdin)) {
                running = 0;
                break;
            }

            input[strcspn(input, "\n")] = '\0';

            if (strcmp(input, "/exit") == 0) {
                running = 0;
                break;
            }

            if (strncmp(input, "/file ", 6) == 0) {
                send_file(input + 6);
            } else if (input[0] != '\0') {
                send_text(input);
            }
        }
    }

    printf("\nВыход из чата.\n");
    free(incoming_data);
    incoming_data = NULL;
    shutdown(sock, SHUT_RDWR);
    close(sock);
    return EXIT_SUCCESS;
}

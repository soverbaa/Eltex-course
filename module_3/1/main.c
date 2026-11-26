#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <errno.h>
#include <signal.h>

#define BUFFER_SIZE 4096
#define NAME_SIZE 1024

static int write_all(int fd, const void *data, size_t size)
{
    const char *p = data;

    while (size > 0) {
        ssize_t n = write(fd, p, size);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return -1;
        p += n;
        size -= (size_t)n;
    }
    return 0;
}

static int read_all(int fd, void *data, size_t size)
{
    char *p = data;

    while (size > 0) {
        ssize_t n = read(fd, p, size);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return -1;
        p += n;
        size -= (size_t)n;
    }
    return 0;
}

static int child_process(int in, int out)
{
    char buffer[BUFFER_SIZE];
    uint32_t name_len;
    int result = 0;

    if (write_all(out, "R", 1) < 0)
        return 1;

    for (;;) {
        if (read_all(in, &name_len, sizeof(name_len)) < 0)
            return 1;

        if (name_len == 0)
            break;

        if (name_len >= NAME_SIZE)
            return 1;

        char name[NAME_SIZE];
        if (read_all(in, name, name_len) < 0)
            return 1;
        name[name_len] = '\0';

        uint64_t size;
        if (read_all(in, &size, sizeof(size)) < 0)
            return 1;

        char output[NAME_SIZE + 8];
        if (snprintf(output, sizeof(output), "%s.copy", name)
            >= (int)sizeof(output))
            return 1;

        int fd = open(output, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        int can_write = fd >= 0;

        if (!can_write) {
            perror(output);
            result = 1;
        }

        while (size > 0) {
            size_t chunk = size < sizeof(buffer)
                         ? (size_t)size : sizeof(buffer);

            if (read_all(in, buffer, chunk) < 0) {
                if (fd >= 0)
                    close(fd);
                return 1;
            }

            if (can_write && write_all(fd, buffer, chunk) < 0) {
                perror("write");
                can_write = 0;
                result = 1;
            }
            size -= chunk;
        }

        if (fd >= 0 && close(fd) < 0) {
            perror("close");
            result = 1;
        }
    }

    return result;
}

static int parent_process(int in, int out, int argc,
                          char **argv, int first_file)
{
    char buffer[BUFFER_SIZE];
    char ready;
    int result = 0;

    if (read_all(in, &ready, 1) < 0 || ready != 'R')
        return 1;

    for (int i = first_file; i < argc; i++) {
        int fd = open(argv[i], O_RDONLY);
        if (fd < 0) {
            perror(argv[i]);
            result = 1;
            continue;
        }

        struct stat st;
        if (fstat(fd, &st) < 0 || st.st_size < 0) {
            perror("fstat");
            close(fd);
            result = 1;
            continue;
        }

        size_t name_len = strlen(argv[i]);
        if (name_len >= NAME_SIZE) {
            fprintf(stderr, "Имя файла слишком длинное\n");
            close(fd);
            result = 1;
            continue;
        }

        uint32_t len = (uint32_t)name_len;
        uint64_t size = (uint64_t)st.st_size;

        if (write_all(out, &len, sizeof(len)) < 0 ||
            write_all(out, argv[i], len) < 0 ||
            write_all(out, &size, sizeof(size)) < 0) {
            close(fd);
            return 1;
        }

        while (size > 0) {
            size_t chunk = size < sizeof(buffer)
                         ? (size_t)size : sizeof(buffer);
            ssize_t n = read(fd, buffer, chunk);

            if (n < 0 && errno == EINTR)
                continue;
            if (n <= 0 || write_all(out, buffer, (size_t)n) < 0) {
                perror("file transfer");
                close(fd);
                return 1;
            }
            size -= (uint64_t)n;
        }

        close(fd);
        printf("Скопирован: %s\n", argv[i]);
    }

    uint32_t end = 0;
    if (write_all(out, &end, sizeof(end)) < 0)
        return 1;

    return result;
}

int main(int argc, char **argv)
{
    int fifo_mode = argc > 1 && strcmp(argv[1], "-p") == 0;
    int first_file = fifo_mode ? 3 : 1;

    if (argc <= first_file) {
        fprintf(stderr, "Использование:\n"
                "  %s file1 file2\n"
                "  %s -p prefix file1 file2\n", argv[0], argv[0]);
        return 1;
    }

    signal(SIGPIPE, SIG_IGN);

    int to_child[2], to_parent[2];
    char fifo_in[NAME_SIZE], fifo_out[NAME_SIZE];

    if (fifo_mode) {
        if (snprintf(fifo_in, sizeof(fifo_in), "%s.to_child",
                     argv[2]) >= (int)sizeof(fifo_in) ||
            snprintf(fifo_out, sizeof(fifo_out), "%s.to_parent",
                     argv[2]) >= (int)sizeof(fifo_out)) {
            fprintf(stderr, "Слишком длинный префикс FIFO\n");
            return 1;
        }

        if (mkfifo(fifo_in, 0600) < 0) {
            perror("mkfifo");
            return 1;
        }
        if (mkfifo(fifo_out, 0600) < 0) {
            perror("mkfifo");
            unlink(fifo_in);
            return 1;
        }
        printf("[Parent] Созданы именованные каналы FIFO\n");
    } else {
        if (pipe(to_child) < 0 || pipe(to_parent) < 0) {
            perror("pipe");
            return 1;
        }
    }

    pid_t pid = fork();
    if (pid < 0) {
        perror("fork");
        if (fifo_mode) {
            unlink(fifo_in);
            unlink(fifo_out);
        } else {
            close(to_child[0]);
            close(to_child[1]);
            close(to_parent[0]);
            close(to_parent[1]);
        }
        return 1;
    }

    int in, out;

    if (pid == 0) {
        if (fifo_mode) {
            in = open(fifo_in, O_RDONLY);
            out = open(fifo_out, O_WRONLY);
        } else {
            close(to_child[1]);
            close(to_parent[0]);
            in = to_child[0];
            out = to_parent[1];
        }

        if (in < 0 || out < 0) {
            perror("child open");
            _exit(1);
        }

        int status = child_process(in, out);
        close(in);
        close(out);
        _exit(status);
    }

    if (fifo_mode) {
        out = open(fifo_in, O_WRONLY);
        in = open(fifo_out, O_RDONLY);
    } else {
        close(to_child[0]);
        close(to_parent[1]);
        out = to_child[1];
        in = to_parent[0];
    }

    int result = 1;
    if (in >= 0 && out >= 0) {
        result = parent_process(in, out, argc, argv, first_file);
        close(in);
        close(out);
    } else {
        perror("parent open");
    }

    int status;
    if (waitpid(pid, &status, 0) < 0 ||
        !WIFEXITED(status) || WEXITSTATUS(status) != 0)
        result = 1;

    if (fifo_mode) {
        unlink(fifo_in);
        unlink(fifo_out);
        printf("[Parent] FIFO удалены\n");
    }

    return result;
}

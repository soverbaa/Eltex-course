#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <errno.h>
#include <arpa/inet.h>
#include <net/if.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/ioctl.h>
#include <linux/if_packet.h>
#include <linux/if_ether.h>
#include <linux/ip.h>
#include <linux/udp.h>

#define INTERFACE "eth0"
#define CHAT_PORT 50000
#define BUFFER_SIZE 65536

static void print_mac(FILE *output, const unsigned char *mac) {
    fprintf(output, "%02x:%02x:%02x:%02x:%02x:%02x",
            mac[0], mac[1], mac[2],
            mac[3], mac[4], mac[5]);
}

static int matches_filter(uint16_t source_port,
                          uint16_t destination_port,
                          int filter) {
    if (filter == 1) {
        return source_port == CHAT_PORT ||
               destination_port == CHAT_PORT;
    }

    return source_port == 53 || destination_port == 53;
}

static void process_packet(const unsigned char *buffer,
                           ssize_t length,
                           struct timespec start,
                           int filter,
                           FILE *file) {
    if (length < (ssize_t)(sizeof(struct ethhdr) +
                           sizeof(struct iphdr)))
        return;

    const struct ethhdr *eth =
        (const struct ethhdr *)buffer;

    if (ntohs(eth->h_proto) != ETH_P_IP)
        return;

    const struct iphdr *ip =
        (const struct iphdr *)(buffer + sizeof(struct ethhdr));

    if (ip->version != 4 || ip->protocol != IPPROTO_UDP)
        return;

    size_t ip_header_size = ip->ihl * 4;

    if (ip_header_size < sizeof(struct iphdr))
        return;

    size_t udp_offset = sizeof(struct ethhdr) + ip_header_size;

    if (length < (ssize_t)(udp_offset + sizeof(struct udphdr)))
        return;

    const struct udphdr *udp =
        (const struct udphdr *)(buffer + udp_offset);

    uint16_t source_port = ntohs(udp->source);
    uint16_t destination_port = ntohs(udp->dest);

    if (!matches_filter(source_port, destination_port, filter))
        return;

    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);

    double elapsed =
        (now.tv_sec - start.tv_sec) +
        (now.tv_nsec - start.tv_nsec) / 1000000000.0;

    char source_ip[INET_ADDRSTRLEN];
    char destination_ip[INET_ADDRSTRLEN];

    inet_ntop(AF_INET, &ip->saddr,
              source_ip, sizeof(source_ip));

    inet_ntop(AF_INET, &ip->daddr,
              destination_ip, sizeof(destination_ip));

    FILE *outputs[] = {stdout, file};

    for (size_t i = 0; i < 2; i++) {
        FILE *out = outputs[i];

        fprintf(out, "\n----------------------------------------\n");
        fprintf(out, "Время захвата: %.6f сек.\n", elapsed);

        fprintf(out, "MAC отправителя: ");
        print_mac(out, eth->h_source);
        fprintf(out, "\n");

        fprintf(out, "MAC получателя:  ");
        print_mac(out, eth->h_dest);
        fprintf(out, "\n");

        fprintf(out, "IP отправителя:  %s\n", source_ip);
        fprintf(out, "IP получателя:   %s\n", destination_ip);

        fprintf(out, "UDP-порт отправителя: %u\n", source_port);
        fprintf(out, "UDP-порт получателя:  %u\n", destination_port);

        fprintf(out, "----------------------------------------\n");

        fflush(out);
    }
}

int main(void) {
    int filter;
    int duration;

    printf("Выберите фильтр:\n");
    printf("1 — UDP-чат (порт %d)\n", CHAT_PORT);
    printf("2 — DNS (порт 53)\n");
    printf("Ваш выбор: ");

    if (scanf("%d", &filter) != 1 ||
        (filter != 1 && filter != 2)) {
        fprintf(stderr, "Некорректный выбор фильтра.\n");
        return EXIT_FAILURE;
    }

    printf("Продолжительность захвата в секундах: ");

    if (scanf("%d", &duration) != 1 || duration <= 0) {
        fprintf(stderr, "Некорректная продолжительность.\n");
        return EXIT_FAILURE;
    }

    unsigned int interface_index =
        if_nametoindex(INTERFACE);

    if (interface_index == 0) {
        perror("if_nametoindex");
        return EXIT_FAILURE;
    }

    int sock = socket(AF_PACKET, SOCK_RAW, htons(ETH_P_ALL));

    if (sock < 0) {
        perror("socket");
        return EXIT_FAILURE;
    }

    struct sockaddr_ll address = {0};

    address.sll_family = AF_PACKET;
    address.sll_protocol = htons(ETH_P_ALL);
    address.sll_ifindex = (int)interface_index;

    if (bind(sock, (struct sockaddr *)&address,
             sizeof(address)) < 0) {
        perror("bind");
        close(sock);
        return EXIT_FAILURE;
    }

    FILE *file = fopen("capture.txt", "w");

    if (!file) {
        perror("fopen");
        close(sock);
        return EXIT_FAILURE;
    }

    printf("\nНачало захвата на интерфейсе %s...\n", INTERFACE);
    printf("Результаты также сохраняются в capture.txt\n");

    struct timespec start;
    clock_gettime(CLOCK_MONOTONIC, &start);

    unsigned char buffer[BUFFER_SIZE];
    unsigned long packet_count = 0;

    while (1) {
        struct timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);

        double elapsed =
            (now.tv_sec - start.tv_sec) +
            (now.tv_nsec - start.tv_nsec) / 1000000000.0;

        if (elapsed >= duration)
            break;

        ssize_t length = recvfrom(sock, buffer, sizeof(buffer),
                                  MSG_DONTWAIT, NULL, NULL);

        if (length < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                struct timespec pause_time = {
                    .tv_sec = 0,
                    .tv_nsec = 1000000
                };
                nanosleep(&pause_time, NULL);
                continue;
            }

            if (errno == EINTR)
                continue;

            perror("recvfrom");
            break;
        }

        unsigned long before = packet_count;

        process_packet(buffer, length, start, filter, file);

        (void)before;
    }

    printf("\nЗахват завершён.\n");
    printf("Результаты сохранены в capture.txt\n");

    fclose(file);
    close(sock);

    return EXIT_SUCCESS;
}

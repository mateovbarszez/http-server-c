#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include <netinet/in.h>
#include <arpa/inet.h>

int main(void)
{
    // 1. Create socket
    int server_fd = socket(AF_INET, SOCK_STREAM, 0);

    if (server_fd == -1)
    {
        perror("Socket creation failed");
        return 1;
    }

    // 2. Configure address
    struct sockaddr_in server_addr = {0};

    server_addr.sin_family = AF_INET;
    server_addr.sin_port = htons(8080);

    if (inet_pton(AF_INET, "127.0.0.1", &server_addr.sin_addr) != 1)
    {
        fprintf(stderr, "Invalid IP address\n");
        close(server_fd);
        return 1;
    }

    // 3. Allow address reuse
    int opt = 1;

    if (setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR,
                   &opt, sizeof(opt)) == -1)
    {
        perror("setsockopt failed");
        close(server_fd);
        return 1;
    }

    // 4. Bind socket
    if (bind(server_fd, (struct sockaddr *)&server_addr,
             sizeof(server_addr)) == -1)
    {
        perror("Bind failed");
        close(server_fd);
        return 1;
    }

    // 5. Listen for connections
    if (listen(server_fd, 10) == -1)
    {
        perror("Listen failed");
        close(server_fd);
        return 1;
    }

    printf("Server running at http://127.0.0.1:8080\n");

    while (1)
    {
        // 6. Accept client
        int client_fd = accept(server_fd, NULL, NULL);

        if (client_fd == -1)
        {
            perror("Accept failed");
            continue;
        }

        // 7. Receive HTTP request headers
        char buffer[4096] = {0};
        size_t total = 0;

        while (total < sizeof(buffer) - 1)
        {
            ssize_t bytes_received = recv(
                client_fd, buffer + total,
                sizeof(buffer) - 1 - total, 0
            );

            if (bytes_received <= 0)
                break;

            total += (size_t)bytes_received;
            buffer[total] = '\0';

            if (strstr(buffer, "\r\n\r\n") != NULL)
                break;
        }

        if (strstr(buffer, "\r\n\r\n") == NULL)
        {
            close(client_fd);
            continue;
        }

        printf("Request:\n%s\n", buffer);

        // 8. Build HTTP response
        const char response[] =
            "HTTP/1.1 200 OK\r\n"
            "Content-Type: text/plain\r\n"
            "Content-Length: 13\r\n"
            "Connection: close\r\n"
            "\r\n"
            "Hello, world!";

        // 9. Send response
        size_t sent = 0;

        while (sent < sizeof(response) - 1)
        {
            ssize_t n = send(
                client_fd, response + sent,
                sizeof(response) - 1 - sent,
                MSG_NOSIGNAL
            );

            if (n <= 0)
                break;

            sent += (size_t)n;
        }

        // 10. Close client connection
        close(client_fd);
    }

    close(server_fd);

    return 0;
}
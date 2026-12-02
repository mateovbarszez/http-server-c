#include <stdio.h>
#include <sys/socket.h>
#include <unistd.h>

int main(void)
{
    int server_fd = socket(AF_INET, SOCK_STREAM, 0);

    if (server_fd == -1)
    {
        perror("Socket creation failed");
        return 1;
    }

    printf("Success\n");
    printf("File descriptor: %i\n", server_fd);

    close(server_fd);

    return 0;
}
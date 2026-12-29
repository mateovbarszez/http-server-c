#include "server.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static unsigned number(const char *text, unsigned maximum)
{
    if (!*text || text[strspn(text, "0123456789")])
        return 0;
    unsigned long value = strtoul(text, NULL, 10);
    return value <= maximum ? (unsigned)value : 0;
}

int main(int argc, char **argv)
{
    Config config = {.port = 8080, .timeout = 10, .limit = 256, .root = "www"};
    int option;
    while ((option = getopt(argc, argv, "p:t:m:r:h")) != -1) {
        switch (option) {
        case 'p': config.port = (uint16_t)number(optarg, 65535); break;
        case 't': config.timeout = number(optarg, 3600); break;
        case 'm': config.limit = number(optarg, 65535); break;
        case 'r': config.root = optarg; break;
        default:
            fprintf(stderr, "Usage: %s [-p port] [-t seconds] [-m clients] [-r directory]\n", argv[0]);
            return option == 'h' ? EXIT_SUCCESS : EXIT_FAILURE;
        }
    }
    if (optind != argc || !config.port || !config.timeout || !config.limit) {
        fprintf(stderr, "Invalid arguments. Use -h for help.\n");
        return EXIT_FAILURE;
    }
    return run_server(config);
}

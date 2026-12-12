// Test helper: tiny HTTP responder on 127.0.0.1:<port>.
// Build: cl /nologo /O1 listen.c ws2_32.lib
#include <winsock2.h>
#include <ws2tcpip.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char** argv) {
    WSADATA w;
    struct sockaddr_in a;
    SOCKET s;
    const char* reply = "HTTP/1.0 200 OK\r\nContent-Length: 2\r\n\r\nok";
    if (argc < 2 || WSAStartup(0x202, &w)) return 1;
    s = socket(AF_INET, SOCK_STREAM, 0);
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons((unsigned short)atoi(argv[1]));
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(s, (struct sockaddr*)&a, sizeof(a)) || listen(s, 8)) return 2;
    for (;;) {
        char buf[1024];
        SOCKET c = accept(s, NULL, NULL);
        if (c == INVALID_SOCKET) continue;
        recv(c, buf, sizeof(buf), 0);
        send(c, reply, (int)strlen(reply), 0);
        shutdown(c, SD_SEND);
        closesocket(c);
    }
}

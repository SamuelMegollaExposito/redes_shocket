#ifndef FTPSERVER_H
#define FTPSERVER_H

#include <netinet/in.h>
#include <sys/socket.h>

#include <atomic>

#include "common.h"

// Crea un socket TCP en escucha en la dirección (orden de red) y puerto dados.
// Con port = 0 el sistema elige un puerto libre. Devuelve -1 si falla (errno
// indica el motivo).
int define_socket_TCP(uint16_t port, in_addr_t address = INADDR_ANY,
                      int backlog = SOMAXCONN);

class FTPServer {
public:
    explicit FTPServer(ServerConfig config);

    // Acepta conexiones hasta que se llama a stop(). Cada cliente se atiende
    // en su propio hilo.
    void run();

    // Detiene el bucle de run(). Es seguro llamarlo desde un manejador de
    // señales.
    void stop();

private:
    ServerConfig config;
    std::atomic<int> msock{-1};
    std::atomic<bool> running{false};
};

#endif

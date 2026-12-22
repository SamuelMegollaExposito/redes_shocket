//****************************************************************************
//                         REDES Y SISTEMAS DISTRIBUIDOS
//
//                     2º de grado de Ingeniería Informática
//
//                        Clase principal del servidor FTP
//
//****************************************************************************

#include "FTPServer.h"

#include <arpa/inet.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <system_error>
#include <thread>

#include "ClientConnection.h"

int define_socket_TCP(uint16_t port, in_addr_t address, int backlog) {
    int s = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (s < 0) {
        return -1;
    }

    // Permite reiniciar el servidor sin esperar a que expire TIME_WAIT.
    int yes = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));

    sockaddr_in local{};
    local.sin_family = AF_INET;
    local.sin_addr.s_addr = address;
    local.sin_port = htons(port);

    if (bind(s, reinterpret_cast<sockaddr *>(&local), sizeof(local)) < 0 ||
        listen(s, backlog) < 0) {
        int saved = errno;
        close(s);
        errno = saved;
        return -1;
    }
    return s;
}

FTPServer::FTPServer(ServerConfig config) : config(std::move(config)) {}

void FTPServer::stop() {
    // Solo funciones async-signal-safe: shutdown() despierta al accept().
    running = false;
    int s = msock.load();
    if (s >= 0) {
        shutdown(s, SHUT_RDWR);
    }
}

void FTPServer::run() {
    int s = define_socket_TCP(config.port);
    if (s < 0) {
        errexit("No se puede escuchar en el puerto %u: %s\n", config.port,
                std::strerror(errno));
    }
    msock = s;
    running = true;

    log_msg("Servidor FTP escuchando en el puerto %u", config.port);
    log_msg("Directorio raíz: %s", config.root.c_str());

    while (running) {
        sockaddr_in client{};
        socklen_t len = sizeof(client);
        int ssock = accept4(s, reinterpret_cast<sockaddr *>(&client), &len,
                            SOCK_CLOEXEC);
        if (ssock < 0) {
            if (!running) {
                break;
            }
            if (errno != EINTR && errno != ECONNABORTED) {
                log_msg("Fallo en accept: %s", std::strerror(errno));
            }
            continue;
        }

        // Cada cliente se atiende en un hilo independiente para poder
        // procesar varias peticiones simultáneamente.
        try {
            std::thread([ssock, cfg = config] {
                ClientConnection connection(ssock, cfg);
                connection.WaitForRequests();
            }).detach();
        } catch (const std::system_error &e) {
            log_msg("No se pudo crear el hilo: %s", e.what());
            close(ssock);
        }
    }

    msock = -1;
    close(s);
    log_msg("Servidor detenido");
}

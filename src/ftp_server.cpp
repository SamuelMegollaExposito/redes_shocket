//****************************************************************************
//                         REDES Y SISTEMAS DISTRIBUIDOS
//
//                     2º de grado de Ingeniería Informática
//
//                     Punto de entrada del servidor FTP
//
//****************************************************************************

#include <getopt.h>
#include <unistd.h>

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>

#include "FTPServer.h"

namespace {

FTPServer *g_server = nullptr;

extern "C" void handle_signal(int) {
    if (g_server != nullptr) {
        g_server->stop();
    }
}

void usage(const char *program) {
    std::printf(
        "Uso: %s [-p puerto] [-d directorio] [-u usuario] [-P contraseña]\n"
        "\n"
        "  -p puerto      Puerto de control (por defecto: 2121)\n"
        "  -d directorio  Directorio que se sirve como raíz \"/\" (por defecto: el actual)\n"
        "  -u usuario     Único usuario permitido (por defecto: cualquiera)\n"
        "  -P contraseña  Contraseña de acceso (por defecto: 1234)\n"
        "  -h             Muestra esta ayuda\n",
        program);
}

}  // namespace

int main(int argc, char **argv) {
    ServerConfig config;

    int opt;
    while ((opt = getopt(argc, argv, "p:d:u:P:h")) != -1) {
        switch (opt) {
        case 'p': {
            char *end = nullptr;
            long port = std::strtol(optarg, &end, 10);
            if (*optarg == '\0' || *end != '\0' || port < 1 || port > 65535) {
                errexit("Puerto no válido: %s\n", optarg);
            }
            config.port = static_cast<uint16_t>(port);
            break;
        }
        case 'd':
            config.root = optarg;
            break;
        case 'u':
            config.user = optarg;
            break;
        case 'P':
            config.password = optarg;
            break;
        case 'h':
            usage(argv[0]);
            return EXIT_SUCCESS;
        default:
            usage(argv[0]);
            return EXIT_FAILURE;
        }
    }

    std::error_code ec;
    std::filesystem::path root = std::filesystem::canonical(config.root, ec);
    if (ec || !std::filesystem::is_directory(root, ec)) {
        errexit("Directorio raíz no válido: %s\n", config.root.c_str());
    }
    config.root = root;

    // Ctrl+C o SIGTERM detienen el servidor de forma ordenada. Sin SA_RESTART
    // para que accept() se interrumpa.
    struct sigaction action {};
    action.sa_handler = handle_signal;
    sigemptyset(&action.sa_mask);
    sigaction(SIGINT, &action, nullptr);
    sigaction(SIGTERM, &action, nullptr);

    // Escribir en un socket cerrado por el cliente no debe matar el proceso.
    std::signal(SIGPIPE, SIG_IGN);

    FTPServer server(config);
    g_server = &server;
    server.run();
    g_server = nullptr;
    return EXIT_SUCCESS;
}

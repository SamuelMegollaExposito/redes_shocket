#ifndef CLIENTCONNECTION_H
#define CLIENTCONNECTION_H

#include <netinet/in.h>

#include <cstdio>
#include <filesystem>
#include <string>

#include "common.h"

// Atiende una sesión FTP completa (RFC 959) sobre un socket de control.
class ClientConnection {
public:
    ClientConnection(int control_socket, const ServerConfig &config);
    ~ClientConnection();

    ClientConnection(const ClientConnection &) = delete;
    ClientConnection &operator=(const ClientConnection &) = delete;

    // Bucle principal: lee órdenes del cliente y las ejecuta hasta QUIT o
    // hasta que se cierre la conexión.
    void WaitForRequests();

private:
    // --- Conexión de control -------------------------------------------
    bool read_command(std::string &command, std::string &argument);
    void dispatch(const std::string &command, const std::string &argument);
    void reply(int code, const char *format, ...) __attribute__((format(printf, 3, 4)));
    void send_raw(const std::string &text);

    // --- Conexión de datos ---------------------------------------------
    int open_data_connection();
    void close_passive();

    // --- Sistema de ficheros virtual -----------------------------------
    bool resolve(const std::string &argument, std::filesystem::path &out) const;
    std::string virtual_path(const std::filesystem::path &real) const;
    void send_listing(const std::string &argument, bool detailed);

    // --- Órdenes FTP ----------------------------------------------------
    void cmd_user(const std::string &arg);
    void cmd_pass(const std::string &arg);
    void cmd_syst(const std::string &arg);
    void cmd_feat(const std::string &arg);
    void cmd_noop(const std::string &arg);
    void cmd_type(const std::string &arg);
    void cmd_mode(const std::string &arg);
    void cmd_stru(const std::string &arg);
    void cmd_pwd(const std::string &arg);
    void cmd_cwd(const std::string &arg);
    void cmd_cdup(const std::string &arg);
    void cmd_port(const std::string &arg);
    void cmd_pasv(const std::string &arg);
    void cmd_list(const std::string &arg);
    void cmd_nlst(const std::string &arg);
    void cmd_retr(const std::string &arg);
    void cmd_stor(const std::string &arg);
    void cmd_dele(const std::string &arg);
    void cmd_mkd(const std::string &arg);
    void cmd_rmd(const std::string &arg);
    void cmd_size(const std::string &arg);
    void cmd_rnfr(const std::string &arg);
    void cmd_rnto(const std::string &arg);
    void cmd_quit(const std::string &arg);

    ServerConfig config;
    std::filesystem::path root;  // Raíz real (canónica) que ve el cliente como "/"
    std::filesystem::path cwd;   // Directorio de trabajo real de esta sesión

    int control_socket;
    FILE *in = nullptr;          // Lectura con buffer de la conexión de control
    std::string peer;            // "ip:puerto" del cliente, para el log

    std::string username;
    bool user_given = false;
    bool logged_in = false;
    int failed_logins = 0;
    bool quit = false;

    sockaddr_in active_addr{};   // Destino indicado con PORT
    bool active_set = false;
    int passive_socket = -1;     // Socket en escucha creado con PASV

    std::filesystem::path rename_from;  // Origen pendiente de RNFR
};

#endif

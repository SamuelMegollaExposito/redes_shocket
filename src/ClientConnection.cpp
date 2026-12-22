//****************************************************************************
//                         REDES Y SISTEMAS DISTRIBUIDOS
//
//                     2º de grado de Ingeniería Informática
//
//              Esta clase procesa una sesión FTP de un cliente.
//
//****************************************************************************

#include "ClientConnection.h"

#include <arpa/inet.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstring>
#include <ctime>
#include <exception>
#include <unordered_map>
#include <vector>

#include "FTPServer.h"

namespace fs = std::filesystem;

namespace {

constexpr size_t kMaxLine = 4096;           // Longitud máxima de una orden
constexpr size_t kBufferSize = 64 * 1024;   // Buffer de transferencia
constexpr int kDataTimeoutMs = 30000;       // Espera máxima al cliente en PASV
constexpr int kMaxLoginAttempts = 3;

// Envía todo el buffer, reintentando escrituras parciales.
bool send_all(int sock, const char *data, size_t len) {
    while (len > 0) {
        ssize_t n = send(sock, data, len, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        data += n;
        len -= static_cast<size_t>(n);
    }
    return true;
}

// Escribe todo el buffer en un descriptor de fichero.
bool write_all(int fd, const char *data, size_t len) {
    while (len > 0) {
        ssize_t n = write(fd, data, len);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        data += n;
        len -= static_cast<size_t>(n);
    }
    return true;
}

// Abre una conexión TCP activa hacia el cliente (modo PORT).
int connect_TCP(const sockaddr_in &address) {
    int s = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (s < 0) {
        return -1;
    }
    if (connect(s, reinterpret_cast<const sockaddr *>(&address), sizeof(address)) < 0) {
        close(s);
        return -1;
    }
    return s;
}

// ¿Está `p` dentro de `root` (o es la propia raíz)?
bool is_within(const fs::path &root, const fs::path &p) {
    auto q = p.begin();
    for (auto r = root.begin(); r != root.end(); ++r, ++q) {
        if (q == p.end() || *r != *q) return false;
    }
    return true;
}

std::string to_upper(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return s;
}

// En las respuestas 257 las comillas de la ruta se duplican (RFC 959).
std::string quote_path(const std::string &path) {
    std::string out;
    for (char c : path) {
        out += c;
        if (c == '"') out += '"';
    }
    return out;
}

std::string permissions_string(mode_t mode) {
    std::string s(10, '-');
    if (S_ISDIR(mode)) s[0] = 'd';
    else if (S_ISLNK(mode)) s[0] = 'l';
    static const char bits[] = "rwxrwxrwx";
    for (int i = 0; i < 9; ++i) {
        if (mode & (1u << (8 - i))) s[i + 1] = bits[i];
    }
    return s;
}

// Línea de listado al estilo de `ls -ln`, que es lo que esperan los clientes.
std::string list_line(const fs::path &path, const std::string &name) {
    struct stat st {};
    if (stat(path.c_str(), &st) != 0) {
        return {};
    }

    std::tm tm{};
    localtime_r(&st.st_mtime, &tm);
    std::time_t now = std::time(nullptr);
    bool recent = st.st_mtime <= now && std::difftime(now, st.st_mtime) < 180.0 * 24 * 3600;
    char date[32];
    std::strftime(date, sizeof(date), recent ? "%b %e %H:%M" : "%b %e  %Y", &tm);

    char prefix[128];
    std::snprintf(prefix, sizeof(prefix), "%s %3lu %-8u %-8u %10lld %s ",
                  permissions_string(st.st_mode).c_str(),
                  static_cast<unsigned long>(st.st_nlink), st.st_uid, st.st_gid,
                  static_cast<long long>(st.st_size), date);
    return prefix + name + "\r\n";
}

}  // namespace

ClientConnection::ClientConnection(int s, const ServerConfig &cfg)
    : config(cfg), root(cfg.root), cwd(cfg.root), control_socket(s) {
    sockaddr_in addr{};
    socklen_t len = sizeof(addr);
    if (getpeername(s, reinterpret_cast<sockaddr *>(&addr), &len) == 0) {
        char ip[INET_ADDRSTRLEN] = "?";
        inet_ntop(AF_INET, &addr.sin_addr, ip, sizeof(ip));
        peer = std::string(ip) + ":" + std::to_string(ntohs(addr.sin_port));
    }

    // Usamos un FILE* solo para leer las órdenes línea a línea; las
    // respuestas se escriben directamente en el socket.
    in = fdopen(s, "r");
    if (in == nullptr) {
        log_msg("[%s] fdopen falló: %s", peer.c_str(), std::strerror(errno));
    }
}

ClientConnection::~ClientConnection() {
    close_passive();
    if (in != nullptr) {
        std::fclose(in);  // También cierra control_socket
    } else {
        close(control_socket);
    }
    log_msg("[%s] Conexión cerrada", peer.c_str());
}

// ---------------------------------------------------------------------------
// Conexión de control
// ---------------------------------------------------------------------------

void ClientConnection::send_raw(const std::string &text) {
    if (!send_all(control_socket, text.data(), text.size())) {
        quit = true;  // El cliente se ha ido
    }
}

void ClientConnection::reply(int code, const char *format, ...) {
    va_list args, copy;
    va_start(args, format);
    va_copy(copy, args);
    int n = std::vsnprintf(nullptr, 0, format, copy);
    va_end(copy);
    std::string text(n > 0 ? static_cast<size_t>(n) : 0, '\0');
    std::vsnprintf(text.data(), text.size() + 1, format, args);
    va_end(args);

    send_raw(std::to_string(code) + " " + text + "\r\n");
}

bool ClientConnection::read_command(std::string &command, std::string &argument) {
    std::string line;
    int c;
    while ((c = std::fgetc(in)) != EOF && c != '\n') {
        if (line.size() < kMaxLine) line.push_back(static_cast<char>(c));
    }
    if (c == EOF && line.empty()) {
        return false;
    }
    if (!line.empty() && line.back() == '\r') {
        line.pop_back();
    }

    size_t space = line.find(' ');
    command = to_upper(line.substr(0, space));
    argument = space == std::string::npos ? "" : line.substr(space + 1);
    return true;
}

void ClientConnection::WaitForRequests() {
    if (in == nullptr) {
        return;
    }
    log_msg("[%s] Nueva conexión", peer.c_str());
    reply(220, "Service ready");

    std::string command, argument;
    while (!quit && read_command(command, argument)) {
        log_msg("[%s] %s %s", peer.c_str(), command.c_str(),
                command == "PASS" ? "****" : argument.c_str());
        try {
            dispatch(command, argument);
        } catch (const std::exception &e) {
            log_msg("[%s] Error procesando %s: %s", peer.c_str(), command.c_str(), e.what());
            reply(451, "Requested action aborted: local error in processing.");
        }
    }
}

void ClientConnection::dispatch(const std::string &command, const std::string &argument) {
    struct Handler {
        void (ClientConnection::*method)(const std::string &);
        bool needs_login;
    };
    static const std::unordered_map<std::string, Handler> handlers = {
        {"USER", {&ClientConnection::cmd_user, false}},
        {"PASS", {&ClientConnection::cmd_pass, false}},
        {"SYST", {&ClientConnection::cmd_syst, false}},
        {"FEAT", {&ClientConnection::cmd_feat, false}},
        {"NOOP", {&ClientConnection::cmd_noop, false}},
        {"QUIT", {&ClientConnection::cmd_quit, false}},
        {"TYPE", {&ClientConnection::cmd_type, true}},
        {"MODE", {&ClientConnection::cmd_mode, true}},
        {"STRU", {&ClientConnection::cmd_stru, true}},
        {"PWD",  {&ClientConnection::cmd_pwd,  true}},
        {"XPWD", {&ClientConnection::cmd_pwd,  true}},
        {"CWD",  {&ClientConnection::cmd_cwd,  true}},
        {"XCWD", {&ClientConnection::cmd_cwd,  true}},
        {"CDUP", {&ClientConnection::cmd_cdup, true}},
        {"XCUP", {&ClientConnection::cmd_cdup, true}},
        {"PORT", {&ClientConnection::cmd_port, true}},
        {"PASV", {&ClientConnection::cmd_pasv, true}},
        {"LIST", {&ClientConnection::cmd_list, true}},
        {"NLST", {&ClientConnection::cmd_nlst, true}},
        {"RETR", {&ClientConnection::cmd_retr, true}},
        {"STOR", {&ClientConnection::cmd_stor, true}},
        {"DELE", {&ClientConnection::cmd_dele, true}},
        {"MKD",  {&ClientConnection::cmd_mkd,  true}},
        {"XMKD", {&ClientConnection::cmd_mkd,  true}},
        {"RMD",  {&ClientConnection::cmd_rmd,  true}},
        {"XRMD", {&ClientConnection::cmd_rmd,  true}},
        {"SIZE", {&ClientConnection::cmd_size, true}},
        {"RNFR", {&ClientConnection::cmd_rnfr, true}},
        {"RNTO", {&ClientConnection::cmd_rnto, true}},
    };

    if (command.empty()) {
        reply(500, "Syntax error, command unrecognized.");
        return;
    }
    auto it = handlers.find(command);
    if (it == handlers.end()) {
        reply(502, "Command not implemented.");
        return;
    }
    if (it->second.needs_login && !logged_in) {
        reply(530, "Please login with USER and PASS.");
        return;
    }
    (this->*(it->second.method))(argument);
}

// ---------------------------------------------------------------------------
// Conexión de datos
// ---------------------------------------------------------------------------

void ClientConnection::close_passive() {
    if (passive_socket >= 0) {
        close(passive_socket);
        passive_socket = -1;
    }
}

// Devuelve el socket de datos listo para usar, o -1 si no se pudo abrir.
int ClientConnection::open_data_connection() {
    if (passive_socket >= 0) {
        pollfd pfd{passive_socket, POLLIN, 0};
        int ready;
        do {
            ready = poll(&pfd, 1, kDataTimeoutMs);
        } while (ready < 0 && errno == EINTR);

        int s = ready > 0 ? accept4(passive_socket, nullptr, nullptr, SOCK_CLOEXEC) : -1;
        close_passive();
        return s;
    }
    if (active_set) {
        active_set = false;
        return connect_TCP(active_addr);
    }
    return -1;
}

// ---------------------------------------------------------------------------
// Sistema de ficheros virtual: el cliente ve `root` como "/" y nunca puede
// salir de él (ni con "..", ni con rutas absolutas, ni con enlaces simbólicos).
// ---------------------------------------------------------------------------

bool ClientConnection::resolve(const std::string &argument, fs::path &out) const {
    fs::path target;
    if (argument.empty()) {
        target = cwd;
    } else if (argument.front() == '/') {
        target = root / fs::path(argument).relative_path();
    } else {
        target = cwd / argument;
    }

    std::error_code ec;
    fs::path canonical = fs::weakly_canonical(target, ec);
    if (ec) {
        return false;
    }
    if (!canonical.has_filename() && canonical != canonical.root_path()) {
        canonical = canonical.parent_path();  // Quita la barra final
    }
    if (!is_within(root, canonical)) {
        return false;
    }
    out = canonical;
    return true;
}

std::string ClientConnection::virtual_path(const fs::path &real) const {
    fs::path rel = real.lexically_relative(root);
    if (rel.empty() || rel == ".") {
        return "/";
    }
    return "/" + rel.generic_string();
}

// ---------------------------------------------------------------------------
// Órdenes de sesión
// ---------------------------------------------------------------------------

void ClientConnection::cmd_user(const std::string &arg) {
    if (arg.empty()) {
        reply(501, "Syntax error in parameters or arguments.");
        return;
    }
    username = arg;
    user_given = true;
    logged_in = false;
    reply(331, "User name okay, need password.");
}

void ClientConnection::cmd_pass(const std::string &arg) {
    if (!user_given) {
        reply(503, "Login with USER first.");
        return;
    }
    bool user_ok = config.user.empty() || username == config.user;
    if (user_ok && arg == config.password) {
        logged_in = true;
        failed_logins = 0;
        log_msg("[%s] Usuario '%s' autenticado", peer.c_str(), username.c_str());
        reply(230, "User logged in, proceed.");
        return;
    }

    user_given = false;
    reply(530, "Login incorrect.");
    if (++failed_logins >= kMaxLoginAttempts) {
        log_msg("[%s] Demasiados intentos fallidos", peer.c_str());
        quit = true;
    }
}

void ClientConnection::cmd_syst(const std::string &) {
    reply(215, "UNIX Type: L8");
}

void ClientConnection::cmd_feat(const std::string &) {
    send_raw("211-Features:\r\n PASV\r\n SIZE\r\n211 End\r\n");
}

void ClientConnection::cmd_noop(const std::string &) {
    reply(200, "NOOP ok.");
}

void ClientConnection::cmd_quit(const std::string &) {
    reply(221, "Goodbye.");
    quit = true;
}

// Los ficheros se transfieren siempre byte a byte (modo binario); se acepta
// TYPE A por compatibilidad con los clientes, que lo usan para los listados.
void ClientConnection::cmd_type(const std::string &arg) {
    std::string type = to_upper(arg);
    if (type == "A" || type == "A N") {
        reply(200, "Switching to ASCII mode.");
    } else if (type == "I" || type == "L 8") {
        reply(200, "Switching to Binary mode.");
    } else {
        reply(504, "Command not implemented for that parameter.");
    }
}

void ClientConnection::cmd_mode(const std::string &arg) {
    if (to_upper(arg) == "S") reply(200, "Mode set to S.");
    else reply(504, "Command not implemented for that parameter.");
}

void ClientConnection::cmd_stru(const std::string &arg) {
    if (to_upper(arg) == "F") reply(200, "Structure set to F.");
    else reply(504, "Command not implemented for that parameter.");
}

// ---------------------------------------------------------------------------
// Navegación por directorios
// ---------------------------------------------------------------------------

void ClientConnection::cmd_pwd(const std::string &) {
    reply(257, "\"%s\" is the current directory.", quote_path(virtual_path(cwd)).c_str());
}

void ClientConnection::cmd_cwd(const std::string &arg) {
    fs::path target;
    std::error_code ec;
    if (resolve(arg, target) && fs::is_directory(target, ec)) {
        cwd = target;
        reply(250, "Directory successfully changed.");
    } else {
        reply(550, "Failed to change directory.");
    }
}

void ClientConnection::cmd_cdup(const std::string &) {
    cmd_cwd("..");
}

// ---------------------------------------------------------------------------
// Modo activo y pasivo
// ---------------------------------------------------------------------------

void ClientConnection::cmd_port(const std::string &arg) {
    unsigned h[4], p[2];
    char extra;
    if (std::sscanf(arg.c_str(), "%u,%u,%u,%u,%u,%u%c", &h[0], &h[1], &h[2], &h[3],
                    &p[0], &p[1], &extra) != 6 ||
        std::any_of(std::begin(h), std::end(h), [](unsigned v) { return v > 255; }) ||
        p[0] > 255 || p[1] > 255) {
        reply(501, "Syntax error in parameters or arguments.");
        return;
    }

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(h[0] << 24 | h[1] << 16 | h[2] << 8 | h[3]);
    uint16_t port = static_cast<uint16_t>(p[0] << 8 | p[1]);
    addr.sin_port = htons(port);

    // Protección frente a "FTP bounce": solo se permite conectar de vuelta a
    // la IP del propio cliente y a puertos no privilegiados.
    sockaddr_in control_peer{};
    socklen_t len = sizeof(control_peer);
    if (getpeername(control_socket, reinterpret_cast<sockaddr *>(&control_peer), &len) < 0 ||
        control_peer.sin_addr.s_addr != addr.sin_addr.s_addr || port < 1024) {
        reply(500, "Illegal PORT command.");
        return;
    }

    close_passive();
    active_addr = addr;
    active_set = true;
    reply(200, "PORT command successful.");
}

void ClientConnection::cmd_pasv(const std::string &) {
    close_passive();
    active_set = false;

    // Se escucha en la misma IP local por la que nos ha llegado el cliente.
    sockaddr_in local{};
    socklen_t len = sizeof(local);
    if (getsockname(control_socket, reinterpret_cast<sockaddr *>(&local), &len) < 0) {
        reply(425, "Can't open passive connection.");
        return;
    }

    int s = define_socket_TCP(0, local.sin_addr.s_addr, 1);
    sockaddr_in bound{};
    len = sizeof(bound);
    if (s < 0 || getsockname(s, reinterpret_cast<sockaddr *>(&bound), &len) < 0) {
        if (s >= 0) close(s);
        reply(425, "Can't open passive connection.");
        return;
    }
    passive_socket = s;

    uint32_t ip = ntohl(local.sin_addr.s_addr);
    uint16_t port = ntohs(bound.sin_port);
    reply(227, "Entering Passive Mode (%u,%u,%u,%u,%u,%u).",
          ip >> 24 & 0xFF, ip >> 16 & 0xFF, ip >> 8 & 0xFF, ip & 0xFF,
          port >> 8 & 0xFF, port & 0xFF);
}

// ---------------------------------------------------------------------------
// Transferencias
// ---------------------------------------------------------------------------

void ClientConnection::send_listing(const std::string &argument, bool detailed) {
    // Algunos clientes envían opciones de ls (p. ej. "LIST -la"): se ignoran.
    std::string target = argument;
    while (!target.empty() && target.front() == '-') {
        size_t space = target.find(' ');
        target = space == std::string::npos ? "" : target.substr(space + 1);
    }

    fs::path path;
    std::error_code ec;
    if (!resolve(target, path) || !fs::exists(path, ec)) {
        close_passive();
        reply(550, "No such file or directory.");
        return;
    }

    std::string listing;
    auto add_entry = [&](const fs::path &entry, const std::string &name) {
        listing += detailed ? list_line(entry, name) : name + "\r\n";
    };
    if (fs::is_directory(path, ec)) {
        std::vector<std::string> names;
        for (const auto &entry : fs::directory_iterator(
                 path, fs::directory_options::skip_permission_denied, ec)) {
            names.push_back(entry.path().filename().string());
        }
        std::sort(names.begin(), names.end());
        for (const auto &name : names) add_entry(path / name, name);
    } else {
        add_entry(path, path.filename().string());
    }

    int data = open_data_connection();
    if (data < 0) {
        reply(425, "Can't open data connection.");
        return;
    }
    reply(150, "Here comes the directory listing.");
    bool ok = send_all(data, listing.data(), listing.size());
    close(data);
    if (ok) reply(226, "Directory send OK.");
    else reply(426, "Connection closed; transfer aborted.");
}

void ClientConnection::cmd_list(const std::string &arg) {
    send_listing(arg, true);
}

void ClientConnection::cmd_nlst(const std::string &arg) {
    send_listing(arg, false);
}

void ClientConnection::cmd_retr(const std::string &arg) {
    fs::path path;
    std::error_code ec;
    if (arg.empty() || !resolve(arg, path) || !fs::is_regular_file(path, ec)) {
        close_passive();
        reply(550, "File not found.");
        return;
    }
    int file = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (file < 0) {
        close_passive();
        reply(550, "Failed to open file.");
        return;
    }

    int data = open_data_connection();
    if (data < 0) {
        close(file);
        reply(425, "Can't open data connection.");
        return;
    }
    auto size = fs::file_size(path, ec);
    reply(150, "Opening BINARY mode data connection for %s (%llu bytes).",
          path.filename().c_str(), static_cast<unsigned long long>(ec ? 0 : size));

    std::vector<char> buffer(kBufferSize);
    bool ok = true;
    ssize_t n;
    while ((n = read(file, buffer.data(), buffer.size())) != 0) {
        if (n < 0) {
            if (errno == EINTR) continue;
            ok = false;
            break;
        }
        if (!send_all(data, buffer.data(), static_cast<size_t>(n))) {
            ok = false;
            break;
        }
    }
    close(file);
    close(data);

    if (ok) reply(226, "Transfer complete.");
    else reply(426, "Connection closed; transfer aborted.");
}

void ClientConnection::cmd_stor(const std::string &arg) {
    fs::path path;
    std::error_code ec;
    if (arg.empty() || !resolve(arg, path) || fs::is_directory(path, ec)) {
        close_passive();
        reply(553, "Requested action not taken. File name not allowed.");
        return;
    }
    int file = open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (file < 0) {
        close_passive();
        reply(550, "Could not create file.");
        return;
    }

    int data = open_data_connection();
    if (data < 0) {
        close(file);
        reply(425, "Can't open data connection.");
        return;
    }
    reply(150, "Ok to send data.");

    std::vector<char> buffer(kBufferSize);
    bool ok = true;
    ssize_t n;
    while ((n = recv(data, buffer.data(), buffer.size(), 0)) != 0) {
        if (n < 0) {
            if (errno == EINTR) continue;
            ok = false;
            break;
        }
        if (!write_all(file, buffer.data(), static_cast<size_t>(n))) {
            ok = false;
            break;
        }
    }
    close(data);
    if (close(file) < 0) ok = false;

    if (ok) reply(226, "Transfer complete.");
    else reply(451, "Requested action aborted: local error in processing.");
}

// ---------------------------------------------------------------------------
// Gestión de ficheros
// ---------------------------------------------------------------------------

void ClientConnection::cmd_dele(const std::string &arg) {
    fs::path path;
    std::error_code ec;
    if (!arg.empty() && resolve(arg, path) && !fs::is_directory(path, ec) &&
        fs::remove(path, ec)) {
        reply(250, "File deleted.");
    } else {
        reply(550, "Delete operation failed.");
    }
}

void ClientConnection::cmd_mkd(const std::string &arg) {
    fs::path path;
    std::error_code ec;
    if (!arg.empty() && resolve(arg, path) && fs::create_directory(path, ec)) {
        reply(257, "\"%s\" created.", quote_path(virtual_path(path)).c_str());
    } else {
        reply(550, "Create directory operation failed.");
    }
}

void ClientConnection::cmd_rmd(const std::string &arg) {
    fs::path path;
    std::error_code ec;
    // fs::remove() solo borra directorios vacíos, igual que rmdir(2).
    if (!arg.empty() && resolve(arg, path) && path != root && path != cwd &&
        fs::is_directory(path, ec) && fs::remove(path, ec)) {
        reply(250, "Remove directory operation successful.");
    } else {
        reply(550, "Remove directory operation failed.");
    }
}

void ClientConnection::cmd_size(const std::string &arg) {
    fs::path path;
    std::error_code ec;
    if (!arg.empty() && resolve(arg, path) && fs::is_regular_file(path, ec)) {
        auto size = fs::file_size(path, ec);
        if (!ec) {
            reply(213, "%llu", static_cast<unsigned long long>(size));
            return;
        }
    }
    reply(550, "Could not get file size.");
}

void ClientConnection::cmd_rnfr(const std::string &arg) {
    fs::path path;
    std::error_code ec;
    if (!arg.empty() && resolve(arg, path) && path != root && fs::exists(path, ec)) {
        rename_from = path;
        reply(350, "Ready for RNTO.");
    } else {
        rename_from.clear();
        reply(550, "RNFR command failed.");
    }
}

void ClientConnection::cmd_rnto(const std::string &arg) {
    if (rename_from.empty()) {
        reply(503, "RNFR required first.");
        return;
    }
    fs::path from = std::move(rename_from);
    rename_from.clear();

    fs::path to;
    std::error_code ec;
    if (!arg.empty() && resolve(arg, to)) {
        fs::rename(from, to, ec);
        if (!ec) {
            reply(250, "Rename successful.");
            return;
        }
    }
    reply(550, "Rename failed.");
}

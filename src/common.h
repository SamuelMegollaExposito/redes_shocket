#ifndef COMMON_H
#define COMMON_H

#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <mutex>
#include <string>

// Configuración del servidor, compartida por todas las conexiones.
struct ServerConfig {
    uint16_t port = 2121;                  // Puerto de la conexión de control
    std::filesystem::path root = ".";      // Directorio raíz que se expone
    std::string user;                      // Usuario requerido (vacío = cualquiera)
    std::string password = "1234";         // Contraseña requerida
};

// Muestra un mensaje de error por stderr y termina el proceso.
[[noreturn]] inline void errexit(const char *format, ...) {
    va_list args;
    va_start(args, format);
    std::vfprintf(stderr, format, args);
    va_end(args);
    std::exit(EXIT_FAILURE);
}

// Log con marca de tiempo por stderr. Es seguro usarlo desde varios hilos.
inline void log_msg(const char *format, ...) __attribute__((format(printf, 1, 2)));
inline void log_msg(const char *format, ...) {
    static std::mutex log_mutex;
    std::lock_guard<std::mutex> lock(log_mutex);

    char stamp[32];
    std::time_t now = std::time(nullptr);
    std::tm tm_now{};
    localtime_r(&now, &tm_now);
    std::strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M:%S", &tm_now);
    std::fprintf(stderr, "[%s] ", stamp);

    va_list args;
    va_start(args, format);
    std::vfprintf(stderr, format, args);
    va_end(args);
    std::fputc('\n', stderr);
}

#endif

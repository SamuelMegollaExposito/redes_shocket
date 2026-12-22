# Servidor FTP en C++ con sockets

[![CI](https://github.com/SamuelMegollaExposito/redes_shocket/actions/workflows/ci.yml/badge.svg)](https://github.com/SamuelMegollaExposito/redes_shocket/actions/workflows/ci.yml)

Servidor FTP sencillo y concurrente escrito en C++17 sobre la API de sockets
POSIX. Implementa el subconjunto del [RFC 959](docs/rfc959.pdf) necesario para
trabajar con clientes reales (`ftp`, `curl`, FileZilla, `ftplib` de Python…),
con modo activo (`PORT`) y pasivo (`PASV`).

Nació como práctica de la asignatura **Redes y Sistemas Distribuidos**
(2º del Grado en Ingeniería Informática) y después se ha revisado para
corregir errores, hacerlo más robusto y añadir pruebas automáticas.

## Características

- **Concurrente**: cada cliente se atiende en su propio hilo (`std::thread`).
- **Modo activo y pasivo** para la conexión de datos.
- **Sistema de ficheros aislado**: el cliente ve el directorio elegido como `/`
  y no puede salir de él con `..`, rutas absolutas ni enlaces simbólicos.
- **Autenticación** configurable por usuario y contraseña, con límite de
  intentos fallidos.
- **Protección frente a *FTP bounce***: `PORT` solo acepta la IP del propio
  cliente y puertos no privilegiados.
- Listados compatibles con `ls -l`, que los clientes gráficos saben interpretar.
- Parada ordenada con `Ctrl+C` / `SIGTERM` y log con marca de tiempo.

## Órdenes soportadas

| Categoría     | Órdenes                                                        |
|---------------|----------------------------------------------------------------|
| Sesión        | `USER`, `PASS`, `QUIT`, `NOOP`, `SYST`, `FEAT`                 |
| Parámetros    | `TYPE` (`A`/`I`), `MODE` (`S`), `STRU` (`F`)                   |
| Directorios   | `PWD`, `CWD`, `CDUP`, `MKD`, `RMD` (y sus variantes `X…`)      |
| Conexión      | `PORT`, `PASV`                                                 |
| Transferencia | `RETR`, `STOR`, `LIST`, `NLST`                                 |
| Ficheros      | `DELE`, `SIZE`, `RNFR`, `RNTO`                                 |

## Requisitos

- Linux (o WSL) con `g++` compatible con C++17 y `make`.
- `python3` para ejecutar las pruebas (solo usa la biblioteca estándar).

En Debian/Ubuntu:

```bash
sudo apt install build-essential python3
```

## Compilación y uso

```bash
make            # genera el ejecutable ./ftp_server
./ftp_server -h # muestra la ayuda
```

```
Uso: ./ftp_server [-p puerto] [-d directorio] [-u usuario] [-P contraseña]

  -p puerto      Puerto de control (por defecto: 2121)
  -d directorio  Directorio que se sirve como raíz "/" (por defecto: el actual)
  -u usuario     Único usuario permitido (por defecto: cualquiera)
  -P contraseña  Contraseña de acceso (por defecto: 1234)
  -h             Muestra esta ayuda
```

Ejemplo: servir `~/compartido` en el puerto 2121 solo para el usuario `samuel`:

```bash
./ftp_server -d ~/compartido -u samuel -P mi_contraseña
```

Y desde otra terminal:

```bash
# Listar el directorio raíz
curl ftp://samuel:mi_contraseña@127.0.0.1:2121/

# Subir y descargar un fichero
curl -T notas.txt ftp://samuel:mi_contraseña@127.0.0.1:2121/
curl ftp://samuel:mi_contraseña@127.0.0.1:2121/notas.txt -o copia.txt
```

> Con el cliente clásico `ftp` usa `ftp -p 127.0.0.1 2121` para el modo pasivo.

## Pruebas

```bash
make test
```

Las pruebas de [`tests/test_ftp_server.py`](tests/test_ftp_server.py) arrancan el
servidor en un puerto libre sobre un directorio temporal y comprueban, con el
cliente `ftplib` de Python: autenticación, navegación, que no se puede salir de
la raíz, subidas y descargas de 300 KB en modo activo y pasivo, listados,
renombrado, borrado, varios clientes simultáneos y la parada con `SIGINT`.
Se ejecutan automáticamente en GitHub Actions en cada *push*.

## Estructura del proyecto

```
.
├── src/
│   ├── ftp_server.cpp        # main(): opciones de línea de órdenes y señales
│   ├── FTPServer.{h,cpp}     # socket de escucha y un hilo por cliente
│   ├── ClientConnection.{h,cpp}  # sesión FTP: órdenes, conexión de datos, rutas
│   └── common.h              # configuración, log y utilidades
├── tests/test_ftp_server.py  # pruebas de integración
├── docs/rfc959.pdf           # especificación del protocolo FTP
└── Makefile
```

## Cómo funciona

FTP usa **dos conexiones TCP**:

1. **Control** (puerto 2121 por defecto): el cliente envía órdenes de texto
   terminadas en `\r\n` y el servidor responde con un código de tres cifras.
   `FTPServer::run()` acepta estas conexiones y lanza un hilo con un
   `ClientConnection` para cada una.
2. **Datos**: se abre una por cada listado o fichero transferido.
   - **Activo (`PORT h1,h2,h3,h4,p1,p2`)**: el cliente indica una IP y un
     puerto (`p1·256 + p2`) y el servidor se conecta a él.
   - **Pasivo (`PASV`)**: el servidor abre un puerto efímero, lo comunica en la
     respuesta `227` y espera a que el cliente se conecte.

Ejemplo de sesión:

```
S: 220 Service ready
C: USER samuel
S: 331 User name okay, need password.
C: PASS mi_contraseña
S: 230 User logged in, proceed.
C: PASV
S: 227 Entering Passive Mode (127,0,0,1,195,80).
C: RETR notas.txt
S: 150 Opening BINARY mode data connection for notas.txt (42 bytes).
S: 226 Transfer complete.
C: QUIT
S: 221 Goodbye.
```

## Limitaciones

Es un proyecto educativo: **no lo expongas a Internet**. La contraseña viaja
en claro (FTP no cifra nada), no hay soporte para IPv6 (`EPSV`/`EPRT`), FTPS
ni reanudación de transferencias (`REST`), y `TYPE A` no convierte los saltos
de línea: todos los ficheros se transfieren en binario.

// disco.c: capa de acceso al fichero que hace de disco.
// Aquí solo se leen y escriben bloques. Nada de inodos ni directorios.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include "miFUSE.h" // BLOCK_SIZE, superbloque, etc. (del contrato)
#include "disco.h"

static int fd_disco = -1; // descriptor de la imagen abierta
static size_t n_bloques = 0;

// Abre la imagen existente. Devuelve 0 o -errno.
int disco_abrir(const char *ruta)
{
    int imagen = open(ruta, O_RDWR);
    if (imagen < 0)
        return -errno;

    struct stat buf;
    if (fstat(imagen, &buf) < 0)
    {
        int e = errno;
        close(imagen);
        return -e;
    }
    if (buf.st_size % BLOCK_SIZE != 0)
    {
        close(imagen);
        return -EINVAL;
    }

    fd_disco = imagen;
    n_bloques = buf.st_size / BLOCK_SIZE;
    return 0;
}

// Crea una imagen nueva de n_bloques bloques, rellena con ceros (la usa mkfs).
int disco_crear(const char *ruta, size_t param_blocks)
{
    int d = open(ruta, O_RDWR | O_CREAT | O_TRUNC, 0644);
    if (d < 0)
        return -errno;

    if (ftruncate(d, (off_t)param_blocks * BLOCK_SIZE) < 0)
    {
        int e = errno;
        close(d);
        return -e;
    }

    fd_disco = d;
    n_bloques = param_blocks;
    return 0;
}

// Lee un bloque entero en buf (BLOCK_SIZE bytes).
int disco_leer_bloque(size_t n, void *buf)
{
    if (fd_disco < 0)
        return -EBADF;
    if (n >= n_bloques)
        return -EINVAL;

    ssize_t res = pread(fd_disco, buf, BLOCK_SIZE, (off_t)n * BLOCK_SIZE);
    if (res < 0)
        return -errno;
    if (res != BLOCK_SIZE)
        return -EIO;
    return 0;
}

// Escribe un bloque entero desde buf.
int disco_escribir_bloque(size_t n, const void *buf)
{
    if (fd_disco < 0)
        return -EBADF;
    if (n >= n_bloques)
        return -EINVAL;

    ssize_t res = pwrite(fd_disco, buf, BLOCK_SIZE, (off_t)n * BLOCK_SIZE);
    if (res < 0)
        return -errno;
    if (res != BLOCK_SIZE)
        return -EIO;
    return 0;
}

// Fuerza la escritura a disco.
int disco_sincronizar(void)
{
    if (fd_disco < 0)
        return -EBADF;
    if (fsync(fd_disco) < 0)
        return -errno;
    return 0;
}

// Cierra la imagen.
void disco_cerrar(void)
{
    if (fd_disco < 0)
        return;

    if (fsync(fd_disco) < 0)
        perror("fsync");
    if (close(fd_disco) < 0)
        perror("close");

    fd_disco = -1;
    n_bloques = 0;
}

// Número total de bloques de la imagen abierta.
size_t disco_num_bloques(void)
{
    return n_bloques;
}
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

// Lee un inodo completo de la tabla.
int disco_leer_inodo(size_t n, struct fs_inode *inode)
{
    if (fd_disco < 0)
        return -EBADF;
    if (inode == NULL)
        return -EINVAL;
    if (n >= TOTAL_INODES)
        return -EINVAL;

    size_t bloque = INODE_TABLE_START + n / INODES_PER_BLOCK;
    size_t desplazamiento = (n % INODES_PER_BLOCK) * INODE_SIZE;
    if (bloque >= n_bloques)
        return -EIO;

    ssize_t res = pread(fd_disco, inode, INODE_SIZE,
                        (off_t)bloque * BLOCK_SIZE + desplazamiento);
    if (res < 0)
        return -errno;
    if (res != INODE_SIZE)
        return -EIO;
    return 0;
}

// Escribe un inodo completo en la tabla.
int disco_escribir_inodo(size_t n, const struct fs_inode *inode)
{
    if (fd_disco < 0)
        return -EBADF;
    if (inode == NULL)
        return -EINVAL;
    if (n >= TOTAL_INODES)
        return -EINVAL;

    size_t bloque = INODE_TABLE_START + n / INODES_PER_BLOCK;
    size_t desplazamiento = (n % INODES_PER_BLOCK) * INODE_SIZE;
    if (bloque >= n_bloques)
        return -EIO;

    ssize_t res = pwrite(fd_disco, inode, INODE_SIZE,
                         (off_t)bloque * BLOCK_SIZE + desplazamiento);
    if (res < 0)
        return -errno;
    if (res != INODE_SIZE)
        return -EIO;
    return 0;
}

int disco_leer_superbloque(struct fs_superblock *superblock)
{
    if (fd_disco < 0)
        return -EBADF;
    if (superblock == NULL)
        return -EINVAL;
    return disco_leer_bloque(SUPERBLOCK_BLOCK, superblock);
}

int disco_escribir_superbloque(const struct fs_superblock *superblock)
{
    if (fd_disco < 0)
        return -EBADF;
    if (superblock == NULL)
        return -EINVAL;
    return disco_escribir_bloque(SUPERBLOCK_BLOCK, superblock);
}

// Reserva el primer inodo libre y actualiza el superbloque.
int disco_reservar_inodo(size_t *n)
{
    if (n == NULL)
        return -EINVAL;

    struct fs_superblock sb;
    uint8_t bitmap[BLOCK_SIZE];
    int resultado = disco_leer_superbloque(&sb);
    if (resultado < 0)
        return resultado;
    if (sb.free_inodes_count == 0)
        return -ENOSPC;

    resultado = disco_leer_bloque(INODE_BITMAP_BLOCK, bitmap);
    if (resultado < 0)
        return resultado;

    for (size_t i = 0; i < TOTAL_INODES; i++)
    {
        if ((bitmap[i / 8] & (uint8_t)(1u << (i % 8))) == 0)
        {
            bitmap[i / 8] |= (uint8_t)(1u << (i % 8));
            resultado = disco_escribir_bloque(INODE_BITMAP_BLOCK, bitmap);
            if (resultado < 0)
                return resultado;

            sb.free_inodes_count--;
            resultado = disco_escribir_superbloque(&sb);
            if (resultado < 0)
                return resultado;

            *n = i;
            return 0;
        }
    }
    return -ENOSPC;
}

// Libera un inodo y actualiza el superbloque.
int disco_liberar_inodo(size_t n)
{
    if (n == 0 || n == RESERVED_INODE || n >= TOTAL_INODES)
        return -EINVAL;

    struct fs_superblock sb;
    uint8_t bitmap[BLOCK_SIZE];
    int resultado = disco_leer_superbloque(&sb);
    if (resultado < 0)
        return resultado;
    resultado = disco_leer_bloque(INODE_BITMAP_BLOCK, bitmap);
    if (resultado < 0)
        return resultado;

    if ((bitmap[n / 8] & (uint8_t)(1u << (n % 8))) == 0)
        return -EINVAL;

    bitmap[n / 8] &= (uint8_t)~(1u << (n % 8));
    resultado = disco_escribir_bloque(INODE_BITMAP_BLOCK, bitmap);
    if (resultado < 0)
        return resultado;

    sb.free_inodes_count++;
    return disco_escribir_superbloque(&sb);
}

// Reserva el primer bloque de datos libre.
int disco_reservar_bloque(size_t *n)
{
    if (n == NULL)
        return -EINVAL;

    struct fs_superblock sb;
    uint8_t bitmap[BLOCK_SIZE];
    int resultado = disco_leer_superbloque(&sb);
    if (resultado < 0)
        return resultado;
    if (sb.free_blocks_count == 0)
        return -ENOSPC;

    resultado = disco_leer_bloque(DATA_BITMAP_BLOCK, bitmap);
    if (resultado < 0)
        return resultado;

    for (size_t i = DATA_BLOCKS_START; i < sb.total_blocks; i++)
    {
        if ((bitmap[i / 8] & (uint8_t)(1u << (i % 8))) == 0)
        {
            bitmap[i / 8] |= (uint8_t)(1u << (i % 8));
            resultado = disco_escribir_bloque(DATA_BITMAP_BLOCK, bitmap);
            if (resultado < 0)
                return resultado;

            sb.free_blocks_count--;
            resultado = disco_escribir_superbloque(&sb);
            if (resultado < 0)
                return resultado;

            *n = i;
            return 0;
        }
    }
    return -ENOSPC;
}

// Libera un bloque de datos y actualiza el superbloque.
int disco_liberar_bloque(size_t n)
{
    if (n < DATA_BLOCKS_START)
        return -EINVAL;

    struct fs_superblock sb;
    uint8_t bitmap[BLOCK_SIZE];
    int resultado = disco_leer_superbloque(&sb);
    if (resultado < 0)
        return resultado;
    if (n >= sb.total_blocks)
        return -EINVAL;

    resultado = disco_leer_bloque(DATA_BITMAP_BLOCK, bitmap);
    if (resultado < 0)
        return resultado;

    if ((bitmap[n / 8] & (uint8_t)(1u << (n % 8))) == 0)
        return -EINVAL;

    bitmap[n / 8] &= (uint8_t)~(1u << (n % 8));
    resultado = disco_escribir_bloque(DATA_BITMAP_BLOCK, bitmap);
    if (resultado < 0)
        return resultado;

    sb.free_blocks_count++;
    return disco_escribir_superbloque(&sb);
}

// Imprime los datos básicos del superbloque y las entradas del raiz.
int disco_dump(void)
{
    struct fs_superblock sb;
    struct fs_inode raiz;
    int resultado = disco_leer_superbloque(&sb);
    if (resultado < 0)
        return resultado;
    resultado = disco_leer_inodo(ROOT_INODE, &raiz);
    if (resultado < 0)
        return resultado;

    printf("magic=0x%04x block_size=%u total_blocks=%u total_inodes=%u\n",
           sb.magic, sb.block_size, sb.total_blocks, sb.total_inodes);
    printf("free_blocks=%u free_inodes=%u\n",
           sb.free_blocks_count, sb.free_inodes_count);
    printf("root links=%u size=%u blocks=%u\n",
           raiz.links_count, raiz.size, raiz.blocks_count);

    for (uint32_t i = 0; i < DIRECT_BLOCKS && raiz.block[i] != 0; i++)
    {
        struct fs_dir_entry entradas[DIR_ENTRIES_PER_BLOCK];
        resultado = disco_leer_bloque(raiz.block[i], entradas);
        if (resultado < 0)
            return resultado;

        for (size_t j = 0; j < DIR_ENTRIES_PER_BLOCK; j++)
        {
            if (entradas[j].inode != NO_INODE)
                printf("  %u %s\n", entradas[j].inode, entradas[j].name);
        }
    }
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
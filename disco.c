// disco.c: capa de acceso al fichero que hace de disco.
// Incluye bloques, inodos, directorios y transacciones sobre la imagen.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <time.h>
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
    if (n == 0 || n == RESERVED_INODE || n == ROOT_INODE || n >= TOTAL_INODES)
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
            uint8_t bloque_cero[BLOCK_SIZE];
            memset(bloque_cero, 0, sizeof(bloque_cero));
            resultado = disco_escribir_bloque(i, bloque_cero);
            if (resultado < 0)
                return resultado;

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

// Busca una entrada por nombre dentro de un directorio.
int buscar_en_dir(size_t ino_dir, const char *nombre, size_t *ino)
{
    if (nombre == NULL || nombre[0] == '\0' || ino == NULL)
        return -EINVAL;
    if (strchr(nombre, '/') != NULL)
        return -EINVAL;
    if (strlen(nombre) > MAX_FILENAME_LEN)
        return -ENAMETOOLONG;

    struct fs_inode dir;
    int resultado = disco_leer_inodo(ino_dir, &dir);
    if (resultado < 0)
        return resultado;
    if ((dir.mode & S_IFMT) != S_IFDIR)
        return -ENOTDIR;

    uint32_t indirect[PTRS_PER_BLOCK];
    if (dir.block[INDIRECT_BLOCK_IDX] != 0)
    {
        resultado = disco_leer_bloque(dir.block[INDIRECT_BLOCK_IDX], indirect);
        if (resultado < 0)
            return resultado;
    }
    else
    {
        memset(indirect, 0, sizeof(indirect));
    }

    size_t bloques = dir.size / BLOCK_SIZE;
    if (dir.size % BLOCK_SIZE != 0)
        bloques++;

    for (size_t logico = 0; logico < bloques; logico++)
    {
        uint32_t bloque;
        if (logico < DIRECT_BLOCKS)
            bloque = dir.block[logico];
        else
            bloque = indirect[logico - DIRECT_BLOCKS];
        if (bloque == 0)
            continue;

        struct fs_dir_entry entradas[DIR_ENTRIES_PER_BLOCK];
        resultado = disco_leer_bloque(bloque, entradas);
        if (resultado < 0)
            return resultado;

        for (size_t i = 0; i < DIR_ENTRIES_PER_BLOCK; i++)
        {
            if (entradas[i].inode != NO_INODE &&
                strcmp(entradas[i].name, nombre) == 0)
            {
                *ino = entradas[i].inode;
                return 0;
            }
        }
    }
    return -ENOENT;
}

// Resuelve una ruta absoluta o relativa desde el directorio raiz.
int ruta_a_inodo(const char *ruta, size_t *ino)
{
    if (ruta == NULL || ruta[0] == '\0' || ino == NULL)
        return -EINVAL;

    if (strcmp(ruta, "/") == 0)
    {
        *ino = ROOT_INODE;
        return 0;
    }

    char copia[strlen(ruta) + 1];
    strcpy(copia, ruta);

    size_t actual = ROOT_INODE;
    char *componente = copia[0] == '/' ? copia + 1 : copia;

    while (componente != NULL && *componente != '\0')
    {
        char *barra = strchr(componente, '/');
        if (barra != NULL)
            *barra = '\0';

        if (strcmp(componente, ".") != 0)
        {
            size_t siguiente;
            int resultado = buscar_en_dir(actual, componente, &siguiente);
            if (resultado < 0)
                return resultado;

            if (barra == NULL)
            {
                *ino = siguiente;
                return 0;
            }

            struct fs_inode siguiente_inode;
            resultado = disco_leer_inodo(siguiente, &siguiente_inode);
            if (resultado < 0)
                return resultado;
            if ((siguiente_inode.mode & S_IFMT) != S_IFDIR)
                return -ENOTDIR;
            actual = siguiente;
        }

        componente = barra == NULL ? NULL : barra + 1;
        while (componente != NULL && *componente == '/')
            componente++;
    }

    *ino = actual;
    return 0;
}

// Separa una ruta en directorio padre y nombre final.
int separar_ruta(const char *ruta, char *dir, size_t tam_dir,
                 char *nombre, size_t tam_nombre)
{
    if (ruta == NULL || dir == NULL || nombre == NULL)
        return -EINVAL;

    size_t longitud = strlen(ruta);
    if (longitud == 0)
        return -EINVAL;

    char copia[longitud + 1];
    strcpy(copia, ruta);
    while (longitud > 1 && copia[longitud - 1] == '/')
        copia[--longitud] = '\0';
    if (strcmp(copia, "/") == 0)
        return -EINVAL;

    char *barra = strrchr(copia, '/');
    char *base = barra == NULL ? copia : barra + 1;
    if (base[0] == '\0')
        return -EINVAL;
    if (strlen(base) > MAX_FILENAME_LEN)
        return -ENAMETOOLONG;
    if (tam_nombre < strlen(base) + 1)
        return -ENAMETOOLONG;

    if (barra == NULL)
    {
        if (tam_dir < 2)
            return -ENAMETOOLONG;
        strcpy(dir, ".");
    }
    else if (barra == copia)
    {
        if (tam_dir < 2)
            return -ENAMETOOLONG;
        strcpy(dir, "/");
    }
    else
    {
        *barra = '\0';
        if (tam_dir < strlen(copia) + 1)
            return -ENAMETOOLONG;
        strcpy(dir, copia);
    }

    strcpy(nombre, base);
    return 0;
}

struct dir_entry_pos
{
    uint32_t block;
    size_t index;
    uint32_t inode;
};

struct tx_block
{
    uint32_t block;
    uint8_t data[BLOCK_SIZE];
};

static struct tx_block *tx_blocks;
static size_t tx_block_count;
static int tx_active;

static int tx_snapshot(uint32_t block)
{
    if (!tx_active)
        return 0;
    for (size_t i = 0; i < tx_block_count; i++)
        if (tx_blocks[i].block == block)
            return 0;

    struct tx_block *grown = realloc(tx_blocks, (tx_block_count + 1) * sizeof(*tx_blocks));
    if (grown == NULL)
        return -ENOMEM;
    tx_blocks = grown;
    tx_blocks[tx_block_count].block = block;
    int rc = disco_leer_bloque(block, tx_blocks[tx_block_count].data);
    if (rc < 0)
        return rc;
    tx_block_count++;
    return 0;
}

int tx_write_block(uint32_t block, const void *data)
{
    int rc = tx_snapshot(block);
    return rc < 0 ? rc : disco_escribir_bloque(block, data);
}

int tx_write_inode(size_t ino, const struct fs_inode *inode)
{
    uint32_t table_block = INODE_TABLE_START + ino / INODES_PER_BLOCK;
    int rc = tx_snapshot(table_block);
    return rc < 0 ? rc : disco_escribir_inodo(ino, inode);
}

int tx_begin(void)
{
    if (tx_active)
        return -EBUSY;
    tx_active = 1;
    tx_block_count = 0;
    int rc = tx_snapshot(SUPERBLOCK_BLOCK);
    if (rc == 0)
        rc = tx_snapshot(INODE_BITMAP_BLOCK);
    if (rc == 0)
        rc = tx_snapshot(DATA_BITMAP_BLOCK);
    if (rc < 0)
    {
        free(tx_blocks);
        tx_blocks = NULL;
        tx_block_count = 0;
        tx_active = 0;
    }
    return rc;
}

// shortcut: rollback handles returned write errors, not power loss; that needs an on-disk journal.
int tx_end(int result)
{
    int rollback_error = 0;
    if (result == 0)
        result = disco_sincronizar();
    if (result < 0)
    {
        for (size_t i = tx_block_count; i > 0; i--)
        {
            struct tx_block *saved = &tx_blocks[i - 1];
            if (disco_escribir_bloque(saved->block, saved->data) < 0)
                rollback_error = 1;
        }
        if (disco_sincronizar() < 0)
            rollback_error = 1;
        if (rollback_error)
            fprintf(stderr, "fallo al restaurar la imagen tras un error de escritura\n");
    }
    free(tx_blocks);
    tx_blocks = NULL;
    tx_block_count = 0;
    tx_active = 0;
    return rollback_error ? -EIO : result;
}

int find_entry(size_t ino_dir, const char *name, struct dir_entry_pos *pos)
{
    struct fs_inode dir;
    int rc = disco_leer_inodo(ino_dir, &dir);
    if (rc < 0)
        return rc;
    if ((dir.mode & S_IFMT) != S_IFDIR)
        return -ENOTDIR;

    size_t blocks = ((size_t)dir.size + BLOCK_SIZE - 1) / BLOCK_SIZE;
    if (blocks > MAX_FILE_BLOCKS)
        return -EIO;
    uint32_t indirect[PTRS_PER_BLOCK] = {0};
    if (dir.block[INDIRECT_BLOCK_IDX] != 0)
    {
        rc = disco_leer_bloque(dir.block[INDIRECT_BLOCK_IDX], indirect);
        if (rc < 0)
            return rc;
    }

    for (size_t logical = 0; logical < blocks; logical++)
    {
        uint32_t block = logical < DIRECT_BLOCKS
                             ? dir.block[logical]
                             : indirect[logical - DIRECT_BLOCKS];
        if (block == 0)
            continue;
        struct fs_dir_entry entries[DIR_ENTRIES_PER_BLOCK];
        rc = disco_leer_bloque(block, entries);
        if (rc < 0)
            return rc;
        for (size_t i = 0; i < DIR_ENTRIES_PER_BLOCK; i++)
        {
            if (entries[i].inode == NO_INODE)
                continue;
            size_t len = strnlen(entries[i].name, sizeof(entries[i].name));
            if (len == sizeof(entries[i].name))
                return -EIO;
            if (strlen(name) == len && memcmp(entries[i].name, name, len) == 0)
            {
                if (pos != NULL)
                    *pos = (struct dir_entry_pos){block, i, entries[i].inode};
                return 0;
            }
        }
    }
    return -ENOENT;
}

int parent_and_name(const char *path, size_t *parent, char *name)
{
    char parent_path[PATH_MAX];
    int rc = separar_ruta(path, parent_path, sizeof(parent_path),
                          name, MAX_FILENAME_LEN + 1);
    if (rc < 0)
        return rc;
    if (name[0] == '\0' || strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
        return -EINVAL;
    return ruta_a_inodo(parent_path, parent);
}

int add_entry(size_t ino_dir, const char *name, size_t ino)
{
    if (name[0] == '\0' || strlen(name) > MAX_FILENAME_LEN ||
        strchr(name, '/') != NULL || strcmp(name, ".") == 0 ||
        strcmp(name, "..") == 0)
        return -EINVAL;
    struct dir_entry_pos pos;
    int rc = find_entry(ino_dir, name, &pos);
    if (rc == 0)
        return -EEXIST;
    if (rc != -ENOENT)
        return rc;

    struct fs_inode dir;
    rc = disco_leer_inodo(ino_dir, &dir);
    if (rc < 0)
        return rc;
    size_t blocks = ((size_t)dir.size + BLOCK_SIZE - 1) / BLOCK_SIZE;
    if (blocks == 0 || blocks > MAX_FILE_BLOCKS)
        return -EIO;

    uint32_t indirect[PTRS_PER_BLOCK] = {0};
    if (dir.block[INDIRECT_BLOCK_IDX] != 0)
    {
        rc = disco_leer_bloque(dir.block[INDIRECT_BLOCK_IDX], indirect);
        if (rc < 0)
            return rc;
    }

    for (size_t logical = 0; logical < blocks; logical++)
    {
        uint32_t block = logical < DIRECT_BLOCKS
                             ? dir.block[logical]
                             : indirect[logical - DIRECT_BLOCKS];
        if (block == 0)
            return -EIO;
        struct fs_dir_entry entries[DIR_ENTRIES_PER_BLOCK];
        rc = disco_leer_bloque(block, entries);
        if (rc < 0)
            return rc;
        for (size_t i = 0; i < DIR_ENTRIES_PER_BLOCK; i++)
        {
            if (entries[i].inode != NO_INODE)
                continue;
            memset(&entries[i], 0, sizeof(entries[i]));
            entries[i].inode = (uint32_t)ino;
            memcpy(entries[i].name, name, strlen(name));
            rc = tx_write_block(block, entries);
            if (rc < 0)
                return rc;
            dir.mtime = dir.ctime = time(NULL);
            return tx_write_inode(ino_dir, &dir);
        }
    }

    if (blocks >= MAX_FILE_BLOCKS)
        return -ENOSPC;
    size_t data_block;
    rc = disco_reservar_bloque(&data_block);
    if (rc < 0)
        return rc;

    size_t indirect_block = 0;
    int new_indirect = 0;
    if (blocks < DIRECT_BLOCKS)
        dir.block[blocks] = (uint32_t)data_block;
    else
    {
        if (dir.block[INDIRECT_BLOCK_IDX] == 0)
        {
            rc = disco_reservar_bloque(&indirect_block);
            if (rc < 0)
            {
                disco_liberar_bloque(data_block);
                return rc;
            }
            dir.block[INDIRECT_BLOCK_IDX] = (uint32_t)indirect_block;
            dir.blocks_count++;
            new_indirect = 1;
        }
        else
            indirect_block = dir.block[INDIRECT_BLOCK_IDX];

        indirect[blocks - DIRECT_BLOCKS] = (uint32_t)data_block;
    }

    struct fs_dir_entry entries[DIR_ENTRIES_PER_BLOCK] = {0};
    entries[0].inode = (uint32_t)ino;
    memcpy(entries[0].name, name, strlen(name));
    rc = tx_write_block((uint32_t)data_block, entries);
    if (rc == 0 && blocks >= DIRECT_BLOCKS)
        rc = tx_write_block((uint32_t)indirect_block, indirect);
    if (rc < 0)
    {
        disco_liberar_bloque(data_block);
        if (new_indirect)
            disco_liberar_bloque(indirect_block);
        return rc;
    }
    if (blocks < DIRECT_BLOCKS)
        dir.block[blocks] = (uint32_t)data_block;
    dir.size += BLOCK_SIZE;
    dir.blocks_count++;
    dir.mtime = dir.ctime = time(NULL);
    rc = tx_write_inode(ino_dir, &dir);
    if (rc < 0)
    {
        disco_liberar_bloque(data_block);
        if (new_indirect)
            disco_liberar_bloque(indirect_block);
    }
    return rc;
}

int remove_entry(size_t ino_dir, const char *name, size_t *ino)
{
    struct dir_entry_pos pos;
    int rc = find_entry(ino_dir, name, &pos);
    if (rc < 0)
        return rc;
    struct fs_dir_entry entries[DIR_ENTRIES_PER_BLOCK];
    rc = disco_leer_bloque(pos.block, entries);
    if (rc < 0)
        return rc;
    if (entries[pos.index].inode != pos.inode)
        return -EIO;
    *ino = pos.inode;
    memset(&entries[pos.index], 0, sizeof(entries[pos.index]));
    rc = tx_write_block(pos.block, entries);
    if (rc < 0)
        return rc;
    struct fs_inode dir;
    rc = disco_leer_inodo(ino_dir, &dir);
    if (rc < 0)
        return rc;
    dir.mtime = dir.ctime = time(NULL);
    return tx_write_inode(ino_dir, &dir);
}

int directory_empty(size_t ino_dir)
{
    struct fs_inode dir;
    int rc = disco_leer_inodo(ino_dir, &dir);
    if (rc < 0)
        return rc;
    size_t blocks = ((size_t)dir.size + BLOCK_SIZE - 1) / BLOCK_SIZE;
    if (blocks > MAX_FILE_BLOCKS)
        return -EIO;
    uint32_t indirect[PTRS_PER_BLOCK] = {0};
    if (dir.block[INDIRECT_BLOCK_IDX] != 0)
    {
        rc = disco_leer_bloque(dir.block[INDIRECT_BLOCK_IDX], indirect);
        if (rc < 0)
            return rc;
    }
    for (size_t logical = 0; logical < blocks; logical++)
    {
        uint32_t block = logical < DIRECT_BLOCKS
                             ? dir.block[logical]
                             : indirect[logical - DIRECT_BLOCKS];
        if (block == 0)
            continue;
        struct fs_dir_entry entries[DIR_ENTRIES_PER_BLOCK];
        rc = disco_leer_bloque(block, entries);
        if (rc < 0)
            return rc;
        for (size_t i = 0; i < DIR_ENTRIES_PER_BLOCK; i++)
        {
            if (entries[i].inode == NO_INODE)
                continue;
            if (strnlen(entries[i].name, sizeof(entries[i].name)) ==
                sizeof(entries[i].name))
                return -EIO;
            if (strcmp(entries[i].name, ".") != 0 &&
                strcmp(entries[i].name, "..") != 0)
                return 0;
        }
    }
    return 1;
}

int free_inode_storage(struct fs_inode *inode)
{
    for (size_t i = 0; i < DIRECT_BLOCKS; i++)
    {
        if (inode->block[i] != 0)
        {
            int rc = tx_snapshot(inode->block[i]);
            if (rc < 0)
                return rc;
            rc = disco_liberar_bloque(inode->block[i]);
            if (rc < 0)
                return rc;
        }
    }
    if (inode->block[INDIRECT_BLOCK_IDX] != 0)
    {
        uint32_t indirect[PTRS_PER_BLOCK];
        int rc = disco_leer_bloque(inode->block[INDIRECT_BLOCK_IDX], indirect);
        if (rc < 0)
            return rc;
        for (size_t i = 0; i < PTRS_PER_BLOCK; i++)
        {
            if (indirect[i] != 0)
            {
                rc = tx_snapshot(indirect[i]);
                if (rc < 0)
                    return rc;
                rc = disco_liberar_bloque(indirect[i]);
                if (rc < 0)
                    return rc;
            }
        }
        rc = tx_snapshot(inode->block[INDIRECT_BLOCK_IDX]);
        if (rc < 0)
            return rc;
        rc = disco_liberar_bloque(inode->block[INDIRECT_BLOCK_IDX]);
        if (rc < 0)
            return rc;
    }
    return 0;
}

int update_dotdot(size_t ino_dir, size_t new_parent)
{
    struct dir_entry_pos pos;
    int rc = find_entry(ino_dir, "..", &pos);
    if (rc < 0)
        return rc;
    struct fs_dir_entry entries[DIR_ENTRIES_PER_BLOCK];
    rc = disco_leer_bloque(pos.block, entries);
    if (rc < 0)
        return rc;
    entries[pos.index].inode = (uint32_t)new_parent;
    return tx_write_block(pos.block, entries);
}

int check_move_cycle(size_t moving, size_t parent)
{
    for (size_t i = 0; i < TOTAL_INODES; i++)
    {
        if (parent == moving)
            return -EINVAL;
        if (parent == ROOT_INODE)
            return 0;
        struct dir_entry_pos pos;
        int rc = find_entry(parent, "..", &pos);
        if (rc < 0)
            return rc;
        if (pos.inode == parent)
            return -EIO;
        parent = pos.inode;
    }
    return -EIO;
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

// Descriptor de la imagen abierta, para pasarlo a FUSE como private_data.
int disco_descriptor(void)
{
    return fd_disco;
}
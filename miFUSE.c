#define FUSE_USE_VERSION 26

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <fuse.h>

#include "disco.h"
#include "miFUSE.h"

static int leer_bloque_fd(int fd, uint32_t bloque, void *buf)
{
    size_t leidos = 0;
    off_t inicio = (off_t)bloque * BLOCK_SIZE;

    while (leidos < BLOCK_SIZE)
    {
        ssize_t n = pread(fd, (char *)buf + leidos, BLOCK_SIZE - leidos,
                          inicio + (off_t)leidos);
        if (n < 0)
        {
            if (errno == EINTR)
                continue;
            return -errno;
        }
        if (n == 0)
            return -EIO;
        leidos += (size_t)n;
    }
    return 0;
}

static int fuse_getattr(const char *path, struct stat *st)
{
    (void)path;
    size_t ino;
    struct fs_inode inode;
    int resultado = ruta_a_inodo(path, &ino);
    if (resultado < 0)
        return resultado;
    resultado = disco_leer_inodo(ino, &inode);
    if (resultado < 0)
        return resultado;

    memset(st, 0, sizeof(*st));
    st->st_ino = ino;
    st->st_mode = inode.mode;
    st->st_nlink = inode.links_count;
    st->st_uid = inode.uid;
    st->st_gid = inode.gid;
    st->st_size = inode.size;
    st->st_blksize = BLOCK_SIZE;
    st->st_blocks = (blkcnt_t)inode.blocks_count * (BLOCK_SIZE / 512);
    st->st_atime = (time_t)inode.atime;
    st->st_mtime = (time_t)inode.mtime;
    st->st_ctime = (time_t)inode.ctime;
    return 0;
}

static int fuse_readdir(const char *path, void *buf, fuse_fill_dir_t filler,
                        off_t offset, struct fuse_file_info *fi)
{
    (void)fi;
    if (offset < 0)
        return -EINVAL;

    size_t ino;
    struct fs_inode dir;
    int resultado = ruta_a_inodo(path, &ino);
    if (resultado < 0)
        return resultado;
    resultado = disco_leer_inodo(ino, &dir);
    if (resultado < 0)
        return resultado;
    if ((dir.mode & S_IFMT) != S_IFDIR)
        return -ENOTDIR;

    size_t bloques = ((size_t)dir.size + BLOCK_SIZE - 1) / BLOCK_SIZE;
    if (bloques > MAX_FILE_BLOCKS)
        return -EIO;

    int fd = *(int *)fuse_get_context()->private_data;
    uint32_t indirect[PTRS_PER_BLOCK] = {0};
    if (dir.block[INDIRECT_BLOCK_IDX] != 0)
    {
        resultado = leer_bloque_fd(fd, dir.block[INDIRECT_BLOCK_IDX], indirect);
        if (resultado < 0)
            return resultado;
    }

    off_t cookie = 0;
    for (size_t logico = 0; logico < bloques; logico++)
    {
        uint32_t bloque = logico < DIRECT_BLOCKS
                              ? dir.block[logico]
                              : indirect[logico - DIRECT_BLOCKS];
        if (bloque == 0)
            continue;

        struct fs_dir_entry entries[DIR_ENTRIES_PER_BLOCK];
        resultado = leer_bloque_fd(fd, bloque, entries);
        if (resultado < 0)
            return resultado;

        for (size_t i = 0; i < DIR_ENTRIES_PER_BLOCK; i++)
        {
            cookie++;
            if (cookie <= offset || entries[i].inode == NO_INODE)
                continue;
            if (memchr(entries[i].name, '\0', sizeof(entries[i].name)) == NULL)
                return -EIO;
            if (filler(buf, entries[i].name, NULL, cookie) != 0)
                return 0;
        }
    }
    return 0;
}

static int fuse_open(const char *path, struct fuse_file_info *fi)
{
    if ((fi->flags & O_ACCMODE) != O_RDONLY)
        return -EROFS;

    size_t ino;
    struct fs_inode inode;
    int resultado = ruta_a_inodo(path, &ino);
    if (resultado < 0)
        return resultado;
    resultado = disco_leer_inodo(ino, &inode);
    if (resultado < 0)
        return resultado;
    if ((inode.mode & S_IFMT) == S_IFDIR)
        return -EISDIR;
    if ((inode.mode & S_IFMT) != S_IFREG)
        return -EINVAL;

    fi->fh = ino;
    return 0;
}

static int fuse_read(const char *path, char *buf, size_t size, off_t offset,
                     struct fuse_file_info *fi)
{
    (void)fi;
    if (offset < 0)
        return -EINVAL;

    size_t ino;
    struct fs_inode inode;
    int resultado = ruta_a_inodo(path, &ino);
    if (resultado < 0)
        return resultado;
    resultado = disco_leer_inodo(ino, &inode);
    if (resultado < 0)
        return resultado;
    if ((inode.mode & S_IFMT) == S_IFDIR)
        return -EISDIR;
    if ((inode.mode & S_IFMT) != S_IFREG)
        return -EINVAL;
    if ((uint64_t)offset >= inode.size || size == 0)
        return 0;

    size_t restantes = inode.size - (size_t)offset;
    if (size > restantes)
        size = restantes;
    if (size > INT_MAX)
        size = INT_MAX;

    uint32_t indirect[PTRS_PER_BLOCK] = {0};
    int fd = *(int *)fuse_get_context()->private_data;
    if (inode.block[INDIRECT_BLOCK_IDX] != 0)
    {
        resultado = leer_bloque_fd(fd, inode.block[INDIRECT_BLOCK_IDX], indirect);
        if (resultado < 0)
            return resultado;
    }

    size_t copiados = 0;
    while (copiados < size)
    {
        size_t posicion = (size_t)offset + copiados;
        size_t logico = posicion / BLOCK_SIZE;
        size_t dentro = posicion % BLOCK_SIZE;
        if (logico >= MAX_FILE_BLOCKS)
            return -EIO;

        uint32_t bloque = logico < DIRECT_BLOCKS
                              ? inode.block[logico]
                              : indirect[logico - DIRECT_BLOCKS];
        size_t tramo = BLOCK_SIZE - dentro;
        if (tramo > size - copiados)
            tramo = size - copiados;

        if (bloque == 0)
            memset(buf + copiados, 0, tramo);
        else
        {
            size_t leidos = 0;
            off_t posicion_disco = (off_t)bloque * BLOCK_SIZE + (off_t)dentro;
            while (leidos < tramo)
            {
                ssize_t n = pread(fd, buf + copiados + leidos, tramo - leidos,
                                  posicion_disco + (off_t)leidos);
                if (n < 0)
                {
                    if (errno == EINTR)
                        continue;
                    return -errno;
                }
                if (n == 0)
                    return -EIO;
                leidos += (size_t)n;
            }
        }
        copiados += tramo;
    }

    return (int)copiados;
}

static struct fuse_operations operaciones = {
    .getattr = fuse_getattr,
    .readdir = fuse_readdir,
    .open = fuse_open,
    .read = fuse_read,
};

int main(int argc, char *argv[])
{
    if (argc < 3)
    {
        fprintf(stderr, "uso: %s imagen punto_de_montaje [opciones FUSE]\n",
                argv[0]);
        return 1;
    }

    int resultado = disco_abrir(argv[1]);
    if (resultado < 0)
    {
        fprintf(stderr, "no se pudo abrir la imagen: %s\n", strerror(-resultado));
        return 1;
    }

    struct fs_superblock sb;
    resultado = disco_leer_superbloque(&sb);
    if (resultado < 0 || sb.magic != FS_MAGIC || sb.block_size != BLOCK_SIZE)
    {
        fprintf(stderr, "imagen no valida\n");
        disco_cerrar();
        return 1;
    }

    int fd = disco_descriptor();
    char **fuse_argv = calloc((size_t)argc + 2, sizeof(*fuse_argv));
    if (fuse_argv == NULL)
    {
        perror("calloc");
        disco_cerrar();
        return 1;
    }

    int fuse_argc = 0;
    fuse_argv[fuse_argc++] = argv[0];
    for (int i = 2; i < argc; i++)
        fuse_argv[fuse_argc++] = argv[i];
    fuse_argv[fuse_argc++] = "-o";
    fuse_argv[fuse_argc++] = "ro";

    int estado = fuse_main(fuse_argc, fuse_argv, &operaciones, &fd);
    free(fuse_argv);
    disco_cerrar();
    return estado;
}

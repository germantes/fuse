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

static size_t open_refs[TOTAL_INODES];
static int reclaim_unlinked_inode(size_t ino, struct fs_inode *inode);
static int drop_file_link(size_t ino, struct fs_inode *inode);

static int fuse_getattr(const char *path, struct stat *st)
{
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

    uint32_t indirect[PTRS_PER_BLOCK] = {0};
    if (dir.block[INDIRECT_BLOCK_IDX] != 0)
    {
        resultado = disco_leer_bloque(dir.block[INDIRECT_BLOCK_IDX], indirect);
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
        resultado = disco_leer_bloque(bloque, entries);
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
    // if ((fi->flags & O_ACCMODE) != O_RDONLY)
    //     return -EROFS;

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
    if (open_refs[ino] == SIZE_MAX)
        return -EMFILE;

    fi->fh = ino;
    open_refs[ino]++;
    return 0;
}

static int fuse_release(const char *path, struct fuse_file_info *fi)
{
    (void)path;
    size_t ino = (size_t)fi->fh;
    if (ino >= TOTAL_INODES || open_refs[ino] == 0)
        return -EINVAL;
    open_refs[ino]--;
    if (open_refs[ino] != 0)
        return 0;

    struct fs_inode inode;
    int rc = disco_leer_inodo(ino, &inode);
    if (rc < 0 || inode.links_count != 0)
        return rc;
    rc = tx_begin();
    if (rc < 0)
        return rc;
    rc = reclaim_unlinked_inode(ino, &inode);
    return tx_end(rc);
}

static int fuse_read(const char *path, char *buf, size_t size, off_t offset,
                     struct fuse_file_info *fi)
{
    if (offset < 0)
        return -EINVAL;

    /* open guarda el inodo en fi->fh; si no hay fi, resolvemos la ruta */
    size_t ino;
    int resultado;
    if (fi != NULL && fi->fh != 0)
        ino = (size_t)fi->fh;
    else
    {
        resultado = ruta_a_inodo(path, &ino);
        if (resultado < 0)
            return resultado;
    }

    struct fs_inode inode;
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
    if (inode.block[INDIRECT_BLOCK_IDX] != 0)
    {
        resultado = disco_leer_bloque(inode.block[INDIRECT_BLOCK_IDX], indirect);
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
            char bloque_buf[BLOCK_SIZE];
            resultado = disco_leer_bloque(bloque, bloque_buf);
            if (resultado < 0)
                return resultado;
            memcpy(buf + copiados, bloque_buf + dentro, tramo);
        }
        copiados += tramo;
    }

    return (int)copiados;
}

static int reclaim_unlinked_inode(size_t ino, struct fs_inode *inode)
{
    int rc = free_inode_storage(inode);
    if (rc < 0)
        return rc;
    struct fs_inode empty = {0};
    rc = tx_write_inode(ino, &empty);
    return rc < 0 ? rc : disco_liberar_inodo(ino);
}

static int remove_rename_destination(size_t parent, const char *name,
                                    const struct dir_entry_pos *pos,
                                    struct fs_inode *inode, int is_dir)
{
    size_t removed;
    int rc = remove_entry(parent, name, &removed);
    if (rc < 0)
        return rc;
    if (removed != pos->inode)
        return -EIO;

    if (is_dir)
    {
        rc = free_inode_storage(inode);
        if (rc < 0)
            return rc;
        struct fs_inode empty = {0};
        rc = tx_write_inode(pos->inode, &empty);
        if (rc < 0)
            return rc;
        rc = disco_liberar_inodo(pos->inode);
        if (rc < 0)
            return rc;
        struct fs_inode parent_inode;
        rc = disco_leer_inodo(parent, &parent_inode);
        if (rc < 0)
            return rc;
        if (parent_inode.links_count > 0)
            parent_inode.links_count--;
        parent_inode.ctime = time(NULL);
        return tx_write_inode(parent, &parent_inode);
    }

    return drop_file_link(pos->inode, inode);
}

static int drop_file_link(size_t ino, struct fs_inode *inode)
{
    if (inode->links_count == 0)
        return -EIO;
    inode->links_count--;
    inode->ctime = time(NULL);
    if (inode->links_count != 0 || open_refs[ino] != 0)
        return tx_write_inode(ino, inode);
    return reclaim_unlinked_inode(ino, inode);
}

static int fuse_unlink(const char *path)
{
    size_t parent, ino;
    char name[MAX_FILENAME_LEN + 1];
    int rc = parent_and_name(path, &parent, name);
    if (rc < 0)
        return rc;
    struct dir_entry_pos pos;
    rc = find_entry(parent, name, &pos);
    if (rc < 0)
        return rc;
    struct fs_inode inode;
    rc = disco_leer_inodo(pos.inode, &inode);
    if (rc < 0)
        return rc;
    if ((inode.mode & S_IFMT) == S_IFDIR)
        return -EISDIR;
    if (inode.links_count == 0)
        return -EIO;

    rc = tx_begin();
    if (rc < 0)
        return rc;
    rc = remove_entry(parent, name, &ino);
    if (rc == 0)
        rc = drop_file_link(ino, &inode);
    return tx_end(rc);
}

static int fuse_mkdir(const char *path, mode_t mode)
{
    size_t parent, ino;
    char name[MAX_FILENAME_LEN + 1];
    int rc = parent_and_name(path, &parent, name);
    if (rc < 0)
        return rc;
    struct dir_entry_pos existing;
    rc = find_entry(parent, name, &existing);
    if (rc == 0)
        return -EEXIST;
    if (rc != -ENOENT)
        return rc;

    rc = tx_begin();
    if (rc < 0)
        return rc;
    rc = disco_reservar_inodo(&ino);
    if (rc < 0)
        return tx_end(rc);
    size_t block;
    rc = disco_reservar_bloque(&block);
    if (rc < 0)
        return tx_end(rc);
    time_t now = time(NULL);
    struct fs_inode inode = {0};
    inode.mode = S_IFDIR | (mode & 07777);
    inode.links_count = 2;
    inode.uid = getuid();
    inode.gid = getgid();
    inode.size = BLOCK_SIZE;
    inode.atime = inode.mtime = inode.ctime = (uint64_t)now;
    inode.blocks_count = 1;
    inode.block[0] = (uint32_t)block;
    rc = tx_write_inode(ino, &inode);
    if (rc < 0)
        return tx_end(rc);

    struct fs_dir_entry entries[DIR_ENTRIES_PER_BLOCK] = {0};
    entries[0].inode = (uint32_t)ino;
    strcpy(entries[0].name, ".");
    entries[1].inode = (uint32_t)parent;
    strcpy(entries[1].name, "..");
    rc = tx_write_block((uint32_t)block, entries);
    if (rc < 0)
        return tx_end(rc);
    rc = add_entry(parent, name, ino);
    if (rc < 0)
        return tx_end(rc);

    struct fs_inode parent_inode;
    rc = disco_leer_inodo(parent, &parent_inode);
    if (rc < 0)
        return tx_end(rc);
    parent_inode.links_count++;
    parent_inode.ctime = time(NULL);
    rc = tx_write_inode(parent, &parent_inode);
    return tx_end(rc);
}

static int fuse_rmdir(const char *path)
{
    size_t parent, ino;
    char name[MAX_FILENAME_LEN + 1];
    int rc = parent_and_name(path, &parent, name);
    if (rc < 0)
        return rc;
    struct dir_entry_pos pos;
    rc = find_entry(parent, name, &pos);
    if (rc < 0)
        return rc;
    if (pos.inode == ROOT_INODE)
        return -EBUSY;
    struct fs_inode inode;
    rc = disco_leer_inodo(pos.inode, &inode);
    if (rc < 0)
        return rc;
    if ((inode.mode & S_IFMT) != S_IFDIR)
        return -ENOTDIR;
    rc = directory_empty(pos.inode);
    if (rc < 0)
        return rc;
    if (rc == 0)
        return -ENOTEMPTY;

    rc = tx_begin();
    if (rc < 0)
        return rc;
    rc = remove_entry(parent, name, &ino);
    if (rc < 0)
        return tx_end(rc);
    rc = free_inode_storage(&inode);
    if (rc < 0)
        return tx_end(rc);
    struct fs_inode parent_inode;
    rc = disco_leer_inodo(parent, &parent_inode);
    if (rc < 0)
        return tx_end(rc);
    if (parent_inode.links_count > 0)
        parent_inode.links_count--;
    parent_inode.ctime = time(NULL);
    rc = tx_write_inode(parent, &parent_inode);
    if (rc < 0)
        return tx_end(rc);
    struct fs_inode empty = {0};
    rc = tx_write_inode(ino, &empty);
    if (rc == 0)
        rc = disco_liberar_inodo(ino);
    return tx_end(rc);
}

static int fuse_rename(const char *path, const char *new_path)
{
    size_t old_parent, new_parent;
    char old_name[MAX_FILENAME_LEN + 1], new_name[MAX_FILENAME_LEN + 1];
    int rc = parent_and_name(path, &old_parent, old_name);
    if (rc < 0)
        return rc;
    rc = parent_and_name(new_path, &new_parent, new_name);
    if (rc < 0)
        return rc;
    struct dir_entry_pos source;
    rc = find_entry(old_parent, old_name, &source);
    if (rc < 0)
        return rc;
    if (old_parent == new_parent && strcmp(old_name, new_name) == 0)
        return 0;
    struct fs_inode inode;
    rc = disco_leer_inodo(source.inode, &inode);
    if (rc < 0)
        return rc;
    int is_dir = (inode.mode & S_IFMT) == S_IFDIR;

    struct dir_entry_pos dest;
    struct fs_inode dest_inode = {0};
    int has_dest = 0;
    rc = find_entry(new_parent, new_name, &dest);
    if (rc == 0)
    {
        if (dest.inode == source.inode)
            return 0;
        has_dest = 1;
        rc = disco_leer_inodo(dest.inode, &dest_inode);
        if (rc < 0)
            return rc;
        int dest_is_dir = (dest_inode.mode & S_IFMT) == S_IFDIR;
        if (is_dir && !dest_is_dir)
            return -ENOTDIR;
        if (!is_dir && dest_is_dir)
            return -EISDIR;
        if (dest_is_dir)
        {
            rc = directory_empty(dest.inode);
            if (rc < 0)
                return rc;
            if (rc == 0)
                return -ENOTEMPTY;
        }
    }
    else if (rc != -ENOENT)
        return rc;

    if (is_dir && old_parent != new_parent)
    {
        rc = check_move_cycle(source.inode, new_parent);
        if (rc < 0)
            return rc;
    }

    rc = tx_begin();
    if (rc < 0)
        return rc;
    if (has_dest)
    {
        rc = remove_rename_destination(new_parent, new_name, &dest,
                                       &dest_inode,
                                       (dest_inode.mode & S_IFMT) == S_IFDIR);
        if (rc < 0)
            return tx_end(rc);
    }

    if (old_parent == new_parent)
    {
        struct fs_dir_entry entries[DIR_ENTRIES_PER_BLOCK];
        rc = disco_leer_bloque(source.block, entries);
        if (rc < 0)
            return tx_end(rc);
        if (entries[source.index].inode != source.inode)
            return tx_end(-EIO);
        memset(entries[source.index].name, 0, sizeof(entries[source.index].name));
        memcpy(entries[source.index].name, new_name, strlen(new_name));
        rc = tx_write_block(source.block, entries);
        if (rc < 0)
            return tx_end(rc);
        struct fs_inode parent_inode;
        rc = disco_leer_inodo(old_parent, &parent_inode);
        if (rc < 0)
            return tx_end(rc);
        parent_inode.mtime = parent_inode.ctime = time(NULL);
        rc = tx_write_inode(old_parent, &parent_inode);
        if (rc == 0)
        {
            inode.ctime = time(NULL);
            rc = tx_write_inode(source.inode, &inode);
        }
        return tx_end(rc);
    }

    rc = add_entry(new_parent, new_name, source.inode);
    if (rc < 0)
        return tx_end(rc);
    size_t removed;
    rc = remove_entry(old_parent, old_name, &removed);
    if (rc < 0)
        return tx_end(rc);
    if (removed != source.inode)
        return tx_end(-EIO);
    if (is_dir)
    {
        rc = update_dotdot(source.inode, new_parent);
        if (rc < 0)
            return tx_end(rc);
        struct fs_inode old_inode, new_inode;
        rc = disco_leer_inodo(old_parent, &old_inode);
        if (rc < 0)
            return tx_end(rc);
        rc = disco_leer_inodo(new_parent, &new_inode);
        if (rc < 0)
            return tx_end(rc);
        if (old_inode.links_count > 0)
            old_inode.links_count--;
        new_inode.links_count++;
        old_inode.ctime = new_inode.ctime = time(NULL);
        rc = tx_write_inode(old_parent, &old_inode);
        if (rc < 0)
            return tx_end(rc);
        rc = tx_write_inode(new_parent, &new_inode);
        if (rc < 0)
            return tx_end(rc);
    }
    inode.ctime = time(NULL);
    rc = tx_write_inode(source.inode, &inode);
    return tx_end(rc);
}

static struct fuse_operations operaciones = {
    .getattr = fuse_getattr,
    .readdir = fuse_readdir,
    .open = fuse_open,
    .release = fuse_release,
    .read = fuse_read,
    // .create = fuse_create, /* TODO paso 6: descomentar cuando exista fuse_create */
    // .write = fuse_write,
    // .truncate = fuse_truncate,
    // .utimens = fuse_utimens,
    .unlink = fuse_unlink,
    .mkdir = fuse_mkdir,
    .rmdir = fuse_rmdir, //que debe devolver `-ENOTEMPTY` si el directorio no está vacío;
    .rename= fuse_rename //quitas la entrada del padre viejo y la añades al nuevo; si es un directorio, actualizas su `..`.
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

    char **fuse_argv = calloc((size_t)argc + 3, sizeof(*fuse_argv)) /* +3 opciones extra, +1 NULL final */;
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
    // fuse_argv[fuse_argc++] = "-o";
    // fuse_argv[fuse_argc++] = "ro";
    fuse_argv[fuse_argc++] = "-o";
    fuse_argv[fuse_argc++] = "use_ino"; /* ls -i muestra nuestros numeros de inodo */
    fuse_argv[fuse_argc++] = "-s"; // con esto lo ejecutamos todo en una sola linea y no hay que poner mutex a la hora de escribir

    int estado = fuse_main(fuse_argc, fuse_argv, &operaciones, NULL);
    free(fuse_argv);
    disco_cerrar();
    return estado;
}

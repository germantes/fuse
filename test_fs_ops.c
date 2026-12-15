#include <assert.h>
#include <errno.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

static long writes;
static long fail_write_at = -1;
static ssize_t test_pwrite(int fd, const void *buf, size_t count, off_t offset);

#define main fuse_daemon_main
#include "miFUSE.c"
#undef main

#define pwrite test_pwrite
#include "disco.c"
#undef pwrite

static ssize_t test_pwrite(int fd, const void *buf, size_t count, off_t offset)
{
    if (writes++ == fail_write_at)
    {
        fail_write_at = -1;
        errno = EIO;
        return -1;
    }
    return pwrite(fd, buf, count, offset);
}

static void set_bit(uint8_t *bitmap, size_t bit)
{
    bitmap[bit / 8] |= (uint8_t)(1u << (bit % 8));
}

static void format_image(const char *path)
{
    const uint32_t total = 128;
    assert(disco_crear(path, total) == 0);

    struct fs_superblock sb = {0};
    sb.magic = FS_MAGIC;
    sb.block_size = BLOCK_SIZE;
    sb.total_blocks = total;
    sb.total_inodes = TOTAL_INODES;
    sb.free_blocks_count = total - DATA_BLOCKS_START - 1;
    sb.free_inodes_count = TOTAL_INODES - 3;
    sb.inode_bitmap_block = INODE_BITMAP_BLOCK;
    sb.data_bitmap_block = DATA_BITMAP_BLOCK;
    sb.inode_table_block = INODE_TABLE_START;
    sb.data_blocks_start = DATA_BLOCKS_START;
    assert(disco_escribir_bloque(SUPERBLOCK_BLOCK, &sb) == 0);

    uint8_t bitmap[BLOCK_SIZE] = {0};
    set_bit(bitmap, 0);
    set_bit(bitmap, 1);
    set_bit(bitmap, ROOT_INODE);
    assert(disco_escribir_bloque(INODE_BITMAP_BLOCK, bitmap) == 0);

    memset(bitmap, 0, sizeof(bitmap));
    for (size_t i = 0; i < DATA_BLOCKS_START + 1; i++)
        set_bit(bitmap, i);
    for (size_t i = total; i < MAX_BLOCKS; i++)
        set_bit(bitmap, i);
    assert(disco_escribir_bloque(DATA_BITMAP_BLOCK, bitmap) == 0);

    struct fs_inode root = {0};
    root.mode = S_IFDIR | 0755;
    root.links_count = 2;
    root.uid = getuid();
    root.gid = getgid();
    root.size = BLOCK_SIZE;
    root.blocks_count = 1;
    root.block[0] = DATA_BLOCKS_START;
    root.atime = root.mtime = root.ctime = (uint64_t)time(NULL);
    assert(disco_escribir_inodo(ROOT_INODE, &root) == 0);

    struct fs_dir_entry entries[DIR_ENTRIES_PER_BLOCK] = {0};
    entries[0].inode = ROOT_INODE;
    strcpy(entries[0].name, ".");
    entries[1].inode = ROOT_INODE;
    strcpy(entries[1].name, "..");
    assert(disco_escribir_bloque(DATA_BLOCKS_START, entries) == 0);
}

static size_t add_test_file(const char *name, const char *content)
{
    size_t ino, block;
    assert(disco_reservar_inodo(&ino) == 0);
    assert(disco_reservar_bloque(&block) == 0);

    struct fs_inode file = {0};
    file.mode = S_IFREG | 0644;
    file.links_count = 1;
    file.uid = getuid();
    file.gid = getgid();
    file.size = (uint32_t)strlen(content);
    file.blocks_count = 1;
    file.block[0] = (uint32_t)block;
    assert(disco_escribir_inodo(ino, &file) == 0);

    uint8_t data[BLOCK_SIZE] = {0};
    memcpy(data, content, strlen(content));
    assert(disco_escribir_bloque(block, data) == 0);

    struct fs_inode root;
    assert(disco_leer_inodo(ROOT_INODE, &root) == 0);
    struct fs_dir_entry entries[DIR_ENTRIES_PER_BLOCK];
    assert(disco_leer_bloque(root.block[0], entries) == 0);
    size_t slot;
    for (slot = 2; slot < DIR_ENTRIES_PER_BLOCK; slot++)
        if (entries[slot].inode == NO_INODE)
            break;
    assert(slot < DIR_ENTRIES_PER_BLOCK);
    entries[slot].inode = (uint32_t)ino;
    strcpy(entries[slot].name, name);
    assert(disco_escribir_bloque(root.block[0], entries) == 0);
    return ino;
}

static int inode_is_allocated(size_t ino)
{
    uint8_t bitmap[BLOCK_SIZE];
    assert(disco_leer_bloque(INODE_BITMAP_BLOCK, bitmap) == 0);
    return (bitmap[ino / 8] & (uint8_t)(1u << (ino % 8))) != 0;
}

int main(void)
{
    char image[] = "/tmp/fuse-fs-ops-XXXXXX";
    int temp = mkstemp(image);
    assert(temp >= 0);
    close(temp);
    format_image(image);

    size_t source = add_test_file("source", "new data");
    size_t target = add_test_file("target", "old data");
    assert(operaciones.rename("/source", "/target") == 0);
    size_t resolved;
    assert(ruta_a_inodo("/source", &resolved) == -ENOENT);
    assert(ruta_a_inodo("/target", &resolved) == 0 && resolved == source);
    assert(!inode_is_allocated(target));
    char read_buf[16] = {0};
    assert(operaciones.read("/target", read_buf, sizeof(read_buf), 0, NULL) == 8);
    assert(memcmp(read_buf, "new data", 8) == 0);

    assert(operaciones.mkdir("/dir-source", 0755) == 0);
    assert(operaciones.mkdir("/dir-target", 0755) == 0);
    size_t dir_source;
    assert(ruta_a_inodo("/dir-source", &dir_source) == 0);
    assert(operaciones.rename("/dir-source", "/dir-target") == 0);
    assert(ruta_a_inodo("/dir-target", &resolved) == 0 && resolved == dir_source);
    assert(operaciones.rmdir("/dir-target") == 0);

    assert(operaciones.mkdir("/dir-source", 0755) == 0);
    assert(operaciones.mkdir("/dir-target", 0755) == 0);
    assert(operaciones.mkdir("/dir-target/child", 0755) == 0);
    assert(operaciones.rename("/dir-source", "/dir-target") == -ENOTEMPTY);
    assert(operaciones.rmdir("/dir-target/child") == 0);
    assert(operaciones.rmdir("/dir-source") == 0);
    assert(operaciones.rmdir("/dir-target") == 0);

    size_t held = add_test_file("held", "still here");
    struct fuse_file_info fi = {0};
    assert(operaciones.open("/held", &fi) == 0);
    assert((size_t)fi.fh == held);
    assert(operaciones.unlink("/held") == 0);
    assert(inode_is_allocated(held));
    memset(read_buf, 0, sizeof(read_buf));
    assert(operaciones.read("/held", read_buf, 10, 0, &fi) == 10);
    assert(memcmp(read_buf, "still here", 10) == 0);
    assert(operaciones.mkdir("/reuse", 0755) == 0);
    assert(ruta_a_inodo("/reuse", &resolved) == 0 && resolved != held);
    assert(operaciones.release("/held", &fi) == 0);
    assert(!inode_is_allocated(held));
    assert(operaciones.rmdir("/reuse") == 0);

    assert(operaciones.mkdir("/left", 0755) == 0);
    assert(operaciones.mkdir("/right", 0755) == 0);
    assert(operaciones.mkdir("/left/child", 0755) == 0);
    assert(operaciones.rename("/left/child", "/right/child") == 0);
    size_t right, parent;
    assert(ruta_a_inodo("/right", &right) == 0);
    assert(ruta_a_inodo("/right/child/..", &parent) == 0 && parent == right);
    assert(operaciones.mkdir("/right/child/grand", 0755) == 0);
    assert(operaciones.rmdir("/right/child") == -ENOTEMPTY);
    assert(operaciones.rename("/right", "/right/child/moved") == -EINVAL);
    assert(operaciones.rmdir("/right/child/grand") == 0);
    assert(operaciones.rmdir("/right/child") == 0);
    assert(operaciones.rmdir("/left") == 0);
    assert(operaciones.rmdir("/right") == 0);

    assert(operaciones.mkdir("/many", 0755) == 0);
    size_t many_ino;
    assert(ruta_a_inodo("/many", &many_ino) == 0);
    for (int i = 0; i < 15; i++)
    {
        char path[32];
        snprintf(path, sizeof(path), "/many/d%d", i);
        assert(operaciones.mkdir(path, 0755) == 0);
    }
    assert(ruta_a_inodo("/many/d14", &resolved) == 0);
    struct fs_inode many;
    assert(disco_leer_inodo(many_ino, &many) == 0);
    assert(many.size == 2 * BLOCK_SIZE);
    assert(operaciones.rmdir("/many") == -ENOTEMPTY);
    for (int i = 0; i < 15; i++)
    {
        char path[32];
        snprintf(path, sizeof(path), "/many/d%d", i);
        assert(operaciones.rmdir(path) == 0);
    }
    assert(operaciones.rmdir("/many") == 0);

    size_t fault_source = add_test_file("fault-source", "rollback");
    assert(operaciones.mkdir("/fault-dir", 0755) == 0);
    fail_write_at = writes + 3;
    assert(operaciones.rename("/fault-source", "/fault-dir/moved") == -EIO);
    fail_write_at = -1;
    assert(ruta_a_inodo("/fault-source", &resolved) == 0 &&
           resolved == fault_source);
    assert(ruta_a_inodo("/fault-dir/moved", &resolved) == -ENOENT);
    assert(operaciones.rmdir("/fault-dir") == 0);

    disco_cerrar();
    unlink(image);
    return 0;
}

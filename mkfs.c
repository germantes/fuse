#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <time.h>
#include <sys/stat.h>
#include "miFUSE.h"

static int fd; /* descriptor de la imagen */

/* Escribe un bloque entero (4096 bytes) en la posición del bloque n */
static void escribir_bloque(uint32_t n, const void *buf)
{
    if (pwrite(fd, buf, BLOCK_SIZE, (off_t)n * BLOCK_SIZE) != BLOCK_SIZE)
    {
        perror("pwrite");
        exit(1);
    }
}

/* Pone a 1 el bit n de un bitmap */
static void marcar_bit(uint8_t *bitmap, uint32_t n)
{
    bitmap[n / 8] |= (1 << (n % 8));
}

int main(int argc, char *argv[])
{
    if (argc != 3)
    {
        fprintf(stderr, "uso: %s imagen num_bloques\n", argv[0]);
        return 1;
    }
    uint32_t total = atoi(argv[2]); /* p. ej. 2048 bloques = 8 MB */
    /* TODO 0: si total <= 36 o total > MAX_BLOCKS, error y salir */
    if (total <= 36 || total > MAX_BLOCKS)
    {
        fprintf(stderr, "num_bloques debe estar entre 37 y %d\n", MAX_BLOCKS);
        return 1;
    }
    fd = open(argv[1], O_RDWR | O_CREAT | O_TRUNC, 0644);
    if (fd < 0)
    {
        perror("open");
        return 1;
    }
    if (ftruncate(fd, (off_t)total * BLOCK_SIZE) != 0) /* imagen del tamaño justo, toda a ceros */
    {
        perror("ftruncate");
        return 1;
    }

    /* 1. Superbloque (apartado 3) */
    struct fs_superblock sb;
    memset(&sb, 0, sizeof sb);
    sb.magic = FS_MAGIC;
    /* TODO 1: rellena block_size, total_blocks, total_inodes,
       free_blocks_count, free_inodes_count y los 4 campos de posiciones */
    sb.block_size = BLOCK_SIZE;
    sb.total_blocks = total;
    sb.total_inodes = TOTAL_INODES;
    sb.free_blocks_count = total - 35 - 1;
    sb.free_inodes_count = TOTAL_INODES - 3;
    sb.inode_bitmap_block = INODE_BITMAP_BLOCK;
    sb.data_bitmap_block = DATA_BITMAP_BLOCK;
    sb.inode_table_block = INODE_TABLE_BLOCKS;
    sb.data_blocks_start = DATA_BLOCKS_START;
    escribir_bloque(SUPERBLOCK_BLOCK, &sb);

    /* 2. Bitmap de inodos (apartado 2) */
    uint8_t bitmap[BLOCK_SIZE];
    memset(bitmap, 0, sizeof bitmap);
    /* TODO 2: marca los inodos 0, 1 y 2 con marcar_bit */
    marcar_bit(bitmap, 0);
    marcar_bit(bitmap, 1);
    marcar_bit(bitmap, 2);
    escribir_bloque(INODE_BITMAP_BLOCK, bitmap);

    /* 3. Bitmap de bloques (apartado 2) */
    memset(bitmap, 0, sizeof bitmap);
    /* TODO 3: un bucle que marque los bloques 0..35 y otro que marque
       desde total hasta MAX_BLOCKS - 1 */
    for (uint32_t i = 0; i < 36; i++)
    {
        marcar_bit(bitmap, i);
    }
    for (uint32_t i = total; i < MAX_BLOCKS; i++)
    {
        marcar_bit(bitmap, i);
    }

    escribir_bloque(DATA_BITMAP_BLOCK, bitmap);

    /* 4. Inodo raíz (apartado 6). La tabla ya está a ceros: solo escribimos el 2 */
    struct fs_inode raiz;
    memset(&raiz, 0, sizeof raiz);
    /* TODO 4: mode = S_IFDIR | 0755, links_count, size, blocks_count,
       block[0] = DATA_BLOCKS_START, atime/mtime/ctime = time(NULL),
       uid = getuid(), gid = getgid() */
    raiz.mode = S_IFDIR | 0755;
    raiz.links_count = ROOT_INODE;
    raiz.size = BLOCK_SIZE;
    raiz.blocks_count = 1;
    raiz.block[0] = DATA_BLOCKS_START;
    raiz.atime = time(NULL);
    raiz.mtime = time(NULL);
    raiz.ctime = time(NULL);
    raiz.uid = getuid();
    raiz.gid = getgid();
    pwrite(fd, &raiz, sizeof raiz, (off_t)INODE_TABLE_START * BLOCK_SIZE + ROOT_INODE * INODE_SIZE);

    /* 5. Primer bloque del raíz: sus entradas "." y ".." (apartado 5) */
    struct fs_dir_entry entradas[DIR_ENTRIES_PER_BLOCK];
    memset(entradas, 0, sizeof entradas);
    /* TODO 5: entradas[0] = "." con inodo 2, entradas[1] = ".." con inodo 2
       (el nombre se copia con strcpy en .name) */
    strcpy(entradas[0].name, ".");
    entradas[0].inode = 2;
    strcpy(entradas[1].name, "..");
    entradas[1].inode = 2;

    escribir_bloque(DATA_BLOCKS_START, entradas);

    close(fd);
    printf("Imagen %s creada con %u bloques\n", argv[1], total);
    return 0;
}
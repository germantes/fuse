#ifndef FS_SPEC_H
#define FS_SPEC_H

#include <stdint.h>

/* =========================================================================
 * CONTRATO DEL FORMATO DEL SISTEMA DE FICHEROS (versión 1)
 *
 * Este fichero define el formato en disco que comparten los dos equipos.
 * Una imagen creada por la implementación de un equipo debe poder montarse,
 * leerse y modificarse con la del otro. Si algo no está escrito aquí, se
 * acuerda entre los dos equipos y se añade a este fichero.
 *
 * Reglas generales:
 *  - Todos los enteros se guardan en little-endian (el orden nativo de x86).
 *  - La imagen es una secuencia de bloques de BLOCK_SIZE bytes. El bloque n
 *    empieza en el byte n * BLOCK_SIZE del fichero imagen.
 *  - Los números de bloque son SIEMPRE absolutos (desde el inicio de la
 *    imagen). El valor 0 en un puntero de bloque significa "sin bloque"
 *    (el bloque 0 es el superbloque y nunca se usa como bloque de datos).
 *  - Todo bloque que se reserva se rellena a ceros antes de usarlo.
 *  - Las fechas son segundos desde el 1-1-1970 UTC (tiempo Unix).
 * ========================================================================= */

/* =========================================================================
 * 1. CONSTANTES GENERALES
 * ========================================================================= */
#define FS_MAGIC 0xEF53       /* Número mágico (el clásico de ext2) */
#define BLOCK_SIZE 4096       /* Tamaño de bloque: 4 KB */
#define MAX_FILENAME_LEN 251  /* 251 caracteres + '\0' = 252 bytes */

/* Distribución fija de bloques (imagen de hasta 128 MB = 32768 bloques) */
#define SUPERBLOCK_BLOCK 0    /* Bloque 0: superbloque */
#define INODE_BITMAP_BLOCK 1  /* Bloque 1: bitmap de inodos */
#define DATA_BITMAP_BLOCK 2   /* Bloque 2: bitmap de bloques */
#define INODE_TABLE_START 3   /* Bloque 3: inicio de la tabla de inodos */
#define INODE_TABLE_BLOCKS 32 /* 32 bloques * 32 inodos/bloque = 1024 inodos */
#define DATA_BLOCKS_START (INODE_TABLE_START + INODE_TABLE_BLOCKS) /* Bloque 35 */
#define MAX_BLOCKS (BLOCK_SIZE * 8) /* 32768: lo que cabe en un bitmap de 1 bloque */

/* Inodos */
#define INODE_SIZE 128                             /* Tamaño fijo de cada inodo */
#define INODES_PER_BLOCK (BLOCK_SIZE / INODE_SIZE) /* 32 inodos por bloque */
#define TOTAL_INODES (INODE_TABLE_BLOCKS * INODES_PER_BLOCK) /* 1024 */
#define NO_INODE 0      /* Reservado: en una entrada de directorio = entrada libre */
#define RESERVED_INODE 1 /* Reservado, no se usa (como en ext2) */
#define ROOT_INODE 2    /* El directorio raíz '/' es siempre el inodo 2 */

/* Punteros de bloques en el inodo */
#define DIRECT_BLOCKS 12      /* 12 * 4 KB = 48 KB directos */
#define INDIRECT_BLOCK_IDX 12 /* Índice 12: puntero indirecto simple */
#define TOTAL_BLOCK_PTRS 13   /* 12 directos + 1 indirecto simple */
#define PTRS_PER_BLOCK (BLOCK_SIZE / sizeof(uint32_t)) /* 1024 punteros (+4 MB) */
#define MAX_FILE_BLOCKS (DIRECT_BLOCKS + PTRS_PER_BLOCK) /* 1036 bloques ~ 4,05 MB */

/* Directorios */
#define DIR_ENTRY_SIZE 256
#define DIR_ENTRIES_PER_BLOCK (BLOCK_SIZE / DIR_ENTRY_SIZE) /* 16 */

/* =========================================================================
 * 2. BITMAPS (bloques 1 y 2)
 *
 *  - Bit a 1 = ocupado, bit a 0 = libre.
 *  - El bit n está en el byte n / 8, máscara (1 << (n % 8)): se empieza por
 *    el bit menos significativo de cada byte (como ext2).
 *  - Bitmap de inodos (bloque 1): el bit n es el inodo n. Solo se usan los
 *    bits 0..TOTAL_INODES-1. Los inodos 0 y 1 están siempre marcados.
 *  - Bitmap de bloques (bloque 2): el bit n es el bloque ABSOLUTO n de la
 *    imagen. Los bloques 0..DATA_BLOCKS_START-1 (0..34) están siempre
 *    marcados. Los bits >= total_blocks se marcan a 1 para que nunca se
 *    reserven bloques fuera de la imagen.
 * ========================================================================= */

/* =========================================================================
 * 3. SUPERBLOQUE (bloque 0, ocupa 4096 bytes)
 *
 *  - total_blocks = tamaño de la imagen / BLOCK_SIZE (máximo MAX_BLOCKS).
 *  - total_inodes = TOTAL_INODES (1024), incluidos los reservados 0 y 1.
 *  - free_blocks_count y free_inodes_count se mantienen al día: se reescribe
 *    el superbloque en disco cada vez que se reserva o libera algo.
 *  - Recién formateado: free_inodes_count = 1021 (todos menos 0, 1 y 2) y
 *    free_blocks_count = total_blocks - 35 - 1 (el bloque del raíz).
 *  - Al montar, si magic != FS_MAGIC o block_size != BLOCK_SIZE, se rechaza
 *    la imagen.
 * ========================================================================= */
struct fs_superblock {
    uint32_t magic;             /* Debe ser FS_MAGIC (0xEF53) */
    uint32_t block_size;        /* BLOCK_SIZE (4096) */
    uint32_t total_blocks;      /* Número total de bloques de la imagen */
    uint32_t total_inodes;      /* Número total de inodos (1024) */

    uint32_t free_blocks_count; /* Bloques libres (para statfs) */
    uint32_t free_inodes_count; /* Inodos libres (para statfs) */

    uint32_t inode_bitmap_block; /* INODE_BITMAP_BLOCK (1) */
    uint32_t data_bitmap_block;  /* DATA_BITMAP_BLOCK (2) */
    uint32_t inode_table_block;  /* INODE_TABLE_START (3) */
    uint32_t data_blocks_start;  /* DATA_BLOCKS_START (35) */

    uint8_t padding[4056];       /* Relleno hasta 4096 bytes (a ceros) */
} __attribute__((packed));

/* =========================================================================
 * 4. INODO (128 bytes exactos)
 *
 *  - El inodo n está en la posición n de la tabla, contando desde 0:
 *      bloque  = INODE_TABLE_START + n / INODES_PER_BLOCK
 *      offset  = (n % INODES_PER_BLOCK) * INODE_SIZE   (dentro del bloque)
 *  - mode: valores estándar de Linux, tipo | permisos. Tipos admitidos:
 *    S_IFREG (0100000), S_IFDIR (0040000), S_IFLNK (0120000).
 *  - links_count: 1 para un fichero nuevo (+1 por cada enlace duro extra);
 *    2 + número de subdirectorios para un directorio. Cuando llega a 0, se
 *    liberan sus bloques y el inodo.
 *  - uid/gid: identificadores numéricos (los del proceso que lo crea).
 *  - size: tamaño en bytes. Ficheros: bytes de contenido. Directorios:
 *    número de bloques del directorio * BLOCK_SIZE. Enlaces simbólicos:
 *    longitud de la ruta destino (sin '\0').
 *  - atime/mtime/ctime: tiempo Unix en segundos.
 *  - blocks_count: número de bloques de 4 KB asignados al inodo, INCLUIDO
 *    el bloque indirecto si existe. (En getattr: st_blocks = blocks_count*8,
 *    porque st_blocks va en unidades de 512 bytes).
 *  - block[0..11]: bloques directos; el bloque lógico i (bytes
 *    i*4096 .. i*4096+4095 del fichero) está en block[i].
 *  - block[12]: bloque indirecto con PTRS_PER_BLOCK punteros uint32_t; el
 *    bloque lógico i >= 12 está en el puntero (i - 12) de ese bloque.
 *  - Un puntero a 0 dentro del tamaño del fichero es un hueco y se lee como
 *    ceros. Al truncar, se liberan los bloques que quedan fuera del tamaño
 *    (y el indirecto si ya no apunta a nada) y sus punteros se ponen a 0.
 *  - Enlaces simbólicos: la ruta destino se guarda en el primer bloque de
 *    datos (block[0]), sin '\0' final.
 *  - padding: a ceros.
 * ========================================================================= */
struct fs_inode {
    uint16_t mode;        /* Tipo de archivo + permisos */
    uint16_t links_count; /* Contador de enlaces duros */
    uint32_t uid;         /* Usuario propietario */
    uint32_t gid;         /* Grupo propietario */
    uint32_t size;        /* Tamaño en bytes */

    uint64_t atime;       /* Último acceso */
    uint64_t mtime;       /* Última modificación del contenido */
    uint64_t ctime;       /* Último cambio de metadatos */

    uint32_t blocks_count;            /* Bloques de 4 KB asignados (con el indirecto) */
    uint32_t block[TOTAL_BLOCK_PTRS]; /* [0..11] directos, [12] indirecto (0 = sin bloque) */

    uint8_t padding[32];  /* Relleno hasta 128 bytes */
} __attribute__((packed));

/* =========================================================================
 * 5. ENTRADA DE DIRECTORIO (256 bytes exactos, 16 por bloque)
 *
 *  - El contenido de un directorio son sus bloques de datos, llenos de
 *    entradas fs_dir_entry. Se recorren todas las entradas de todos sus
 *    bloques (block[0..11] y, si existe, los del indirecto).
 *  - inode == NO_INODE (0): entrada libre. Al borrar, se pone inode a 0 y se
 *    rellena name a ceros. Los huecos se reutilizan; no se compacta.
 *  - Las dos primeras entradas del primer bloque son siempre "." (el propio
 *    directorio) y ".." (el padre). En el raíz, ".." apunta al inodo 2.
 *  - Cuando no queda ninguna entrada libre, se reserva un bloque nuevo (a
 *    ceros), se añade al directorio y se suma BLOCK_SIZE a su size.
 *  - name: terminado en '\0' y relleno a ceros hasta el final. Distingue
 *    mayúsculas de minúsculas, no puede contener '/' ni estar vacío, y como
 *    máximo tiene MAX_FILENAME_LEN caracteres (si no, -ENAMETOOLONG).
 *  - Un directorio está vacío cuando solo contiene "." y "..".
 *  - Al mover un directorio a otro padre (rename), se actualiza su entrada
 *    ".." y los links_count del padre viejo (-1) y del nuevo (+1).
 * ========================================================================= */
struct fs_dir_entry {
    uint32_t inode;                  /* Número de inodo (0 = entrada libre) */
    char name[MAX_FILENAME_LEN + 1]; /* Nombre terminado en '\0' */
} __attribute__((packed));

/* =========================================================================
 * 6. IMAGEN RECIÉN FORMATEADA (lo que debe dejar mkfs)
 *
 *  - Superbloque con los valores del apartado 3.
 *  - Bitmap de inodos: bits 0, 1 y 2 a 1.
 *  - Bitmap de bloques: bits 0..34 a 1, bit 35 a 1 (primer bloque del raíz)
 *    y bits >= total_blocks a 1.
 *  - Tabla de inodos a ceros salvo el inodo 2 (raíz):
 *      mode = S_IFDIR | 0755, links_count = 2, size = BLOCK_SIZE,
 *      blocks_count = 1, block[0] = 35, fechas = momento del formateo.
 *  - Bloque 35: entradas "." -> 2 y ".." -> 2; el resto a ceros.
 * ========================================================================= */

/* Comprobaciones en tiempo de compilación: si un tamaño no cuadra, no compila */
_Static_assert(sizeof(struct fs_superblock) == BLOCK_SIZE, "superbloque != 4096 bytes");
_Static_assert(sizeof(struct fs_inode) == INODE_SIZE, "inodo != 128 bytes");
_Static_assert(sizeof(struct fs_dir_entry) == DIR_ENTRY_SIZE, "entrada de directorio != 256 bytes");

#endif /* FS_SPEC_H */

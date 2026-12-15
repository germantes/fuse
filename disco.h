#ifndef DISCO_H
#define DISCO_H
#include <stddef.h>
#include "miFUSE.h"

struct dir_entry_pos
{
    uint32_t block;
    size_t index;
    uint32_t inode;
};


int disco_abrir(const char *ruta);
int disco_crear(const char *ruta, size_t n_bloques);
int disco_leer_bloque(size_t n, void *buf);
int disco_escribir_bloque(size_t n, const void *buf);
int disco_leer_inodo(size_t n, struct fs_inode *inode);
int disco_escribir_inodo(size_t n, const struct fs_inode *inode);
int disco_reservar_inodo(size_t *n);
int disco_liberar_inodo(size_t n);
int disco_reservar_bloque(size_t *n);
int disco_liberar_bloque(size_t n);
int disco_leer_superbloque(struct fs_superblock *superblock);
int disco_escribir_superbloque(const struct fs_superblock *superblock);
int disco_dump(void);
int buscar_en_dir(size_t ino_dir, const char *nombre, size_t *ino);
int ruta_a_inodo(const char *ruta, size_t *ino);
int separar_ruta(const char *ruta, char *dir, size_t tam_dir,
                 char *nombre, size_t tam_nombre);
int disco_sincronizar(void);
void disco_cerrar(void);
size_t disco_num_bloques(void);
int disco_descriptor(void);

int tx_begin(void);
int tx_end(int result);
int tx_write_block(uint32_t block, const void *data);
int tx_write_inode(size_t ino, const struct fs_inode *inode);
int find_entry(size_t ino_dir, const char *name, struct dir_entry_pos *pos);
int parent_and_name(const char *path, size_t *parent, char *name);
int add_entry(size_t ino_dir, const char *name, size_t ino);
int remove_entry(size_t ino_dir, const char *name, size_t *ino);
int directory_empty(size_t ino_dir);
int free_inode_storage(struct fs_inode *inode);
int update_dotdot(size_t ino_dir, size_t new_parent);
int check_move_cycle(size_t moving, size_t parent);

#endif
#ifndef DISCO_H
#define DISCO_H
#include <stddef.h>
#include "miFUSE.h"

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

#endif
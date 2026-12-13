#ifndef DISCO_H
#define DISCO_H
#include <stddef.h>

int disco_abrir(const char *ruta);
int disco_crear(const char *ruta, size_t n_bloques);
int disco_leer_bloque(size_t n, void *buf);
int disco_escribir_bloque(size_t n, const void *buf);
int disco_sincronizar(void);
void disco_cerrar(void);
size_t disco_num_bloques(void);

#endif
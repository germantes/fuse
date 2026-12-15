#include <stdio.h>
#include <string.h>
#include <assert.h>
#include "miFUSE.h"
#include "disco.h"
#include <errno.h>

int main(void)
{
    unsigned char escrito[BLOCK_SIZE], leido[BLOCK_SIZE];

    // 1. Crear una imagen de 16 bloques
    assert(disco_crear("prueba.img", 16) == 0);
    assert(disco_num_bloques() == 16);

    // 2. Escribir un patrón reconocible en el bloque 5
    for (int i = 0; i < BLOCK_SIZE; i++)
        escrito[i] = i % 251;
    assert(disco_escribir_bloque(5, escrito) == 0);

    // 3. Leerlo y comprobar que es igual
    memset(leido, 0, sizeof leido);
    assert(disco_leer_bloque(5, leido) == 0);
    assert(memcmp(escrito, leido, BLOCK_SIZE) == 0);

    // 4. Un bloque que no he tocado debe estar a ceros
    assert(disco_leer_bloque(6, leido) == 0);
    for (int i = 0; i < BLOCK_SIZE; i++)
        assert(leido[i] == 0);

    // 5. Fuera de rango debe fallar
    assert(disco_leer_bloque(16, leido) == -EINVAL);
    assert(disco_escribir_bloque(100, escrito) == -EINVAL);

    // 6. Persistencia: cerrar, reabrir y volver a leer
    assert(disco_sincronizar() == 0);
    disco_cerrar();
    assert(disco_abrir("prueba.img") == 0);
    assert(disco_num_bloques() == 16);
    memset(leido, 0, sizeof leido);
    assert(disco_leer_bloque(5, leido) == 0);
    assert(memcmp(escrito, leido, BLOCK_SIZE) == 0);

    // 7. Con el disco cerrado, todo debe dar -EBADF
    disco_cerrar();
    assert(disco_leer_bloque(0, leido) == -EBADF);

    // 8. Abrir algo que no existe
    assert(disco_abrir("no_existe.img") == -ENOENT);

    printf("Todo OK\n");
    return 0;
}
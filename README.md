# fuse
fuse de dso

Te propongo este orden. Cada paso deja algo que puedes probar antes de pasar al siguiente:

1. **Cierra el formato con el otro equipo.** Repasad las dudas que te pasé antes y corregid el `__attribute__((packed))`. Añade también `_Static_assert(sizeof(struct fs_inode) == 128, "inodo")` y lo mismo para el superbloque y la entrada de directorio. Así, si una estructura mide mal, ni siquiera compila.
2. **`mkfs.c`, todavía sin FUSE.** Crea un fichero imagen con `ftruncate` (con unos 8 MB sobra para probar) y escribe en él:
   - el superbloque;
   - los bitmaps, con los bloques del 0 al 35 y los inodos 0, 1 y 2 marcados como ocupados;
   - el inodo 2 como directorio, con un bloque de datos que contenga `.` y `..`.
   Para comprobarlo, `hexdump -C disco.img | head` debe mostrar `53 ef` al principio.
3. **Capa de disco: `disco.c`.** Unas pocas funciones que usarás en todo lo demás:
   - `leer_bloque` y `escribir_bloque`, con `pread`/`pwrite` en la posición `n*4096`;
   - `leer_inodo` y `escribir_inodo`: el inodo *n* está en el bloque `3 + n/32`, a partir del byte `(n%32)*128`;
   - `reservar` y `liberar` un bit en los bitmaps, actualizando los contadores del superbloque.
   Hazte también un pequeño `dump` que imprima el superbloque y el contenido del raíz. Te servirá para depurar y para comprobar que la imagen del otro equipo es compatible.
4. **Pasar de una ruta a un inodo.** `buscar_en_dir(ino_dir, nombre)` recorre las entradas de un directorio. `ruta_a_inodo("/a/b/c")` empieza en el inodo 2 y va bajando trozo a trozo. Haz también una función que separe una ruta en el directorio padre y el nombre final, porque la necesitarás en `create`, `mkdir` y `rename`.
5. **Montar en solo lectura.** En `main`, abre la imagen y guarda el descriptor en `private_data` en lugar de `structura_mis_datos`. Implementa `getattr`, `readdir`, `open` y `read`. En `read`, el bloque lógico es `offset/4096`: si es menor que 12 usas los punteros directos y, si no, el indirecto. Para tener algo que leer, haz que `mkfs` cree un `hola.txt`. Prueba con `ls -la` y `cat`.
6. **Escritura:** `create`, `write` (reservando bloques a medida que hagan falta), `truncate` (`echo >` lo llama para vaciar el fichero) y `utimens` (lo usa `touch`). La prueba clave es desmontar, volver a montar y comprobar que todo sigue ahí. Copia también un fichero de más de 48 KB para probar el bloque indirecto.
7. **El resto del mínimo:**
   - `unlink`;
   - `mkdir`;
   - `rmdir`, que debe devolver `-ENOTEMPTY` si el directorio no está vacío;
   - `rename`: quitas la entrada del padre viejo y la añades al nuevo; si es un directorio, actualizas su `..`.
8. **Opcionales y prueba cruzada:** `statfs` sale casi gratis con los contadores del superbloque. Al final, montad cada uno la imagen del otro equipo.

Monta siempre con `-f -d`, así ves cada llamada que hace FUSE y sus `printf`. Recuerda devolver `-ENOENT`, `-ENOSPC`, etc. Empieza por el paso 2 y, cuando tengas el `mkfs`, pásamelo y te lo reviso.

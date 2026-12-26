# Grupos y vehículos del guardado activo

DayZ selecciona el guardado con la misión y su `instanceId`. Por ejemplo, con la instancia 73 en Chernarus, copia o restaura **toda** la carpeta `mpmissions/dayzOffline.chernarusplus/storage_73/` con el servidor parado. Dentro deben ir `players.db`, los datos del mundo y la subcarpeta `SimpleGroup/`. Copiar solo `data/`, `players.db` o las copias internas de la economía no garantiza que se incluya el mod.

| Ubicación | Contenido |
|---|---|
| `storage_N/SimpleGroup/` | `groups.json` con los grupos, miembros y anclas de territorio. Incluye sus ficheros `.tmp`, `.bak`, `.bak2` y `.bakslot`. También `vehicles.json`, `.tmp`, `.bak` y los candidatos apartados durante la recuperación. |
| `$profile:SimpleGroup/` | `config.json`, registro de eventos, buzón y estado de administración, recuentos del panel y la marca de migración. Los JSON antiguos se conservan como originales. |

La copia de seguridad debe incluir el directorio completo del guardado. Para un cambio de misión o de número de instancia, ajusta `dayz.players_db` en el panel o agente al nuevo `players.db` y reinícialo. Si el directorio se sustituye por otro con el mismo nombre, se mantiene la misma ruta. La carpeta `profile_dir` sigue apuntando a la de `-profiles=`.

## Primera actualización

1. Para el servidor y guarda una copia del perfil y del guardado anterior. Instala el PBO y el panel actualizados. Arranca primero la misión correspondiente al perfil antiguo.
2. El mod espera a que se restauren las banderas. Si el guardado ya tiene grupos o candidatos de recuperación, solo usa los de ese guardado. Sin banderas con propietario, un mundo nuevo arranca sin grupos heredados.
3. Para importar el perfil se exige un `groups.json` principal válido. Debe haber exactamente una bandera restaurada por grupo con el mismo identificador y a un metro o menos del ancla guardada. No se combinan mundos ni se elige una copia antigua para adivinar quién pertenece al grupo.
4. Si todo coincide, el servidor copia los ficheros de grupos y vehículos sin borrar los originales. Verifica cada copia, deja `$profile:SimpleGroup/storage-migrated` y retira `migration.pending` del guardado. Busca `Imported matching groups and vehicle files` y `Loaded N groups from JSON.` en el log. La marca del perfil impide repetir la importación tras una rotación. Conserva esa marca al restaurar el perfil.
5. Con banderas de propietario y datos ausentes, incompatibles o incompletos, el servidor protege los identificadores y deja los grupos en `READ ONLY`. No borres la marca para forzar otra importación. Con el servidor parado, conserva el directorio afectado y restaura una copia completa que corresponda a ese mundo. Si solo existe el perfil antiguo, comprueba los propietarios y recupera manualmente el conjunto correspondiente en un directorio limpio. Una copia que aún tiene `migration.pending` no es una copia completa.

## Copia automática al actualizar el mod

En el primer arranque de cada versión publicada (`LFPG_BUILD`), antes de leer o tocar nada, el mod copia a `$profile:SimpleGroup/backups/<fecha>_<hora>_build-<versión>/` los ficheros de grupos y vehículos del guardado, `unprotected_drops.json` y `config.json`. Relee cada copia para comprobar que es idéntica. El mod nunca borra ni vuelve a leer esas carpetas.

- La versión ya copiada queda en `storage_N/SimpleGroup/last-build`. Si una copia falla, lo dice el log (`Update backup: INCOMPLETE`), el servidor arranca igual y se reintenta en el siguiente arranque.
- Si `config.json` es de una versión anterior y su copia es correcta, se reescribe con los mismos valores y las opciones nuevas. Una clave que el mod no conoce solo queda en la copia. Si algo falla, el fichero se queda como estaba y las opciones nuevas se aplican solo en memoria.
- No incluye las banderas, los muebles ni los coches, que viven en la persistencia de DayZ: para eso hace falta copiar `storage_N` entera con el servidor parado.
- Al publicar un PBO hay que cambiar `LFPG_BUILD` en `LFPG_UpdateBackup.c`; sin eso no hay copia.

## Recuperar solo el fichero de grupos

1. Para el servidor y guarda el directorio completo antes del cambio.
2. Copia la versión verificada del mismo mundo a `storage_N/SimpleGroup/groups.json`. Conserva las copias frías. Revisa también que las colas de vehículos correspondan al mismo momento.
3. Al arrancar, comprueba la ruta `World data`, el recuento en `Loaded N groups from JSON.` y que no aparezca `READ ONLY`.

## Volver a la versión que usaba el perfil

El formato de los datos no cambia. Con el servidor parado, guarda una copia de ambas carpetas. Para volver al PBO anterior, traslada **una copia verificada de los grupos y vehículos actuales del mismo guardado**, con sus candidatos de recuperación, al perfil de esa versión. Aparta primero los ficheros antiguos para evitar mezclar copias de fechas distintas. Recupera también el panel compatible. Si vas a volver a actualizar después, copia los datos vigentes a su guardado antes de arrancar la versión nueva. El perfil original conservado no recibe los cambios posteriores a la migración.

## Qué cambia en el mundo (SG-08)

Las banderas viven en la persistencia del mapa, no en `groups.json`. Tras el arranque, en el primer tick de validación, el
servidor vuelve a atar a cada grupo restaurado una bandera que esté a menos de 5 m de su ancla (`m_FlagPosition`)
y no pertenezca a ningún grupo cargado.

Eso incluye una bandera que, después de la copia, reclamó **otro** grupo que no existe en la copia restaurada:
esa bandera vuelve al grupo antiguo. El grupo posterior desaparece porque no está en el fichero, y su bandera
pasa al grupo de la copia.

Qué hacer:

- Restaura la copia más reciente que tengas.
- Si después de la copia se disolvió un grupo y otro reclamó su bandera, revisa esas bases tras arrancar: el
  log lo indica con `Boot audit: re-bound orphan flag to group <id>`.
- Si arranca con la red de seguridad armada (`BOOT SAFETY NET` en el log), las disoluciones automáticas se
  quedan paradas esa sesión. Corrige el fichero y reinicia antes de dejar jugar.

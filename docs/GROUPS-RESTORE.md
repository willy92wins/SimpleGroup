# Restaurar groups.json

Notas para el administrador que vuelve a una copia de `groups.json` (por ejemplo, desde una copia externa).

## Cómo

1. Para el servidor.
2. Copia la versión que quieres a `$profile:SimpleGroup/groups.json`. Deja `groups.json.bak` (y `groups.json.bak2`, si existe)
   como están, porque son la copia fría si la restauración sale mal.
3. Arranca y busca en el script log la línea `Loaded N groups from JSON.`. Si sale `READ ONLY`, el fichero no
   verificó: el servidor no escribe nada y los candidatos se quedan en disco.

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

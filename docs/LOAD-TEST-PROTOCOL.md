# Prueba de carga con jugadores reales (#10)

Estado: **PREPARADO, SIN EJECUTAR.** Lo que se puede comprobar sin jugadores está en §6. Los umbrales de §5
son una propuesta: los fija el dueño antes de la prueba.

La #10 no se cierra como aceptación completa mientras sigan abiertos tres puntos:
1. carga de 100-120 jugadores en el hardware y con el conjunto de mods de destino;
2. F06: dos clientes a la vez (invitaciones, transferencia, permisos, sincronización fuera de la burbuja);
3. inspección visual e interacción física.

No hay cliente automatizado que los sustituya: el headless vanilla se cae a los ~7 s (`C0000005`), el
roboclient conecta una identidad y se desconecta, y con CF + Dabs + SimpleGroup el servidor 1.30 Experimental
no compila (#10, prueba gradual del 2026-10-03). Por eso esta prueba necesita personas.

## 1. Qué se sabe ya (mediciones sintéticas, DayZDiag, 2026-10-03)

| Operación | Escenario | Tiempo |
|---|---|---|
| Guardado completo de `groups.json` | 120 grupos | 125-191 ms |
| Recuento de todos los grupos | 24 bases, 1200 cajas | 390-798 ms |
| Consultas de territorio | 20000 positivas y negativas | 67-106 ms |

Son tiempos de un solo hilo sin jugadores. Los dos primeros ocurren dentro de un frame del servidor: un
guardado o un recuento lento es un tirón que notan todos los conectados (#20, SG-25).

## 2. Instrumentación

Config v12, `m_PerfLogEnabled: true` en `$profile:SimpleGroup/config.json`. Con eso el script log del
servidor lleva:

```
[SimpleGroup] Perf log: enabled (save, recalibration, vehicles, bases and tick timings)
[SimpleGroup] perf calibration ticks=<n> over_ms=<ms> ticks_per_ms=<r>
[SimpleGroup] perf save ms=<ms> ticks=<n> groups=<g> ok=<0|1> bytes=<b> check_ticks=<n> write_ticks=<n> verify_ticks=<n> copy_ticks=<n>
[SimpleGroup] perf recalibrate ms=<ms> ticks=<n> groups=<g> steps=<s> max_ticks=<t>
[SimpleGroup] perf vehicles ms=<ms> ticks=<n> flags=<f> steps=<s> max_ticks=<t>
[SimpleGroup] perf bases ms=<ms> ticks=<n> flags=<f>
[SimpleGroup] perf tick ms=<ms> ticks=<n> groups=<g> flags=<f>
```

- `perf vehicles` y `perf recalibrate` son la suma del trabajo de una pasada repartida: `steps` es el numero
  de pasos (uno cada 0,1 s) y `max_ticks` el del paso mas largo.
- `perf save`: cada guardado completo (alta, baja, expulsión, cambio de líder, renombrado, upgrade, huérfanos).
- `perf recalibrate`: el recuento de todos los grupos (≈60 s tras el arranque y luego cada
  `m_RecalibrationIntervalSeconds`).
- La calibración se hace una vez, 250 ms después del arranque. Si `ticks_per_ms` sale 0 o negativo, los `ms`
  no valen (quedan en -1) y se usan los `ticks` en bruto.

Además, para la prueba:
- `m_RecalibrationIntervalSeconds: 300`, para tener 12 recuentos por hora en vez de 2. Se vuelve a 1800 al
  acabar.
- `m_EventsEnabled: true` si el panel lo usa: los eventos `save_failed` y `build_blocked` salen en su bandeja.
- El FPS del servidor sale de la herramienta del host o del panel. Antes de la prueba hay que comprobar dónde
  se lee y con qué frecuencia. Este mod no lo mide.

## 3. Preparación (el día antes)

1. Build del commit a probar: anotar el sha del commit y el sha256 del PBO.
2. Mismo hardware y mismo conjunto de mods que en producción.
3. Copia completa del `storage_N` de la misión, incluida la subcarpeta `SimpleGroup/` con grupos y vehículos.
   Usa una misión de prueba y un perfil aparte con su propia configuración. Consulta [cómo restaurar el guardado](GROUPS-RESTORE.md).
4. Arranque en vacío con la config de §2. Comprobar en el script log las líneas `Perf log: enabled` y
   `perf calibration`, y que no hay ningún `[SimpleGroup:ERR]`.
5. Reloj común: anotar la hora UTC de cada fase para cruzarla con el log y con lo que digan los jugadores.

## 4. Guion (≈90 min)

| Fase | Jugadores | Qué se hace | Qué se mira |
|---|---|---|---|
| A, 15 min | 20 | Entrar, crear grupos, invitar, aceptar, salir | `perf save` por cada cambio; FPS base |
| B, 20 min | 60 | Izar banderas T1, subir a T2/T3, colocar muebles, cavar huertos | `build_blocked` correctos; `perf recalibrate` |
| C, 30 min | 100-120 | Juego libre; a la vez: muertes con mochila llena, soltar y recoger objetos, cambios de líder | Tirones que la gente note (hora); `perf save` y `perf recalibrate` bajo carga |
| D, 10 min | 100-120 | 5-10 grupos se disuelven y se refundan casi a la vez | Ráfaga de guardados; sincronización de la lista de miembros |
| E, 15 min | — | Reinicio del servidor y reconexión | Mismos grupos, banderas y recuentos tras el reinicio; ninguna línea ERR |

F06 va dentro de A y D: siempre hay al menos dos clientes del mismo grupo, uno lejos (fuera de la burbuja,
>1 km), para comprobar invitación, transferencia de líder, expulsión y que la lista se actualiza en los dos.

Inspección visual (cualquier fase): materiales de los mástiles T1/T2/T3, nombres de los huecos de la bandera
en el idioma del cliente, panel de grupo, holograma del kit en zona propia y ajena.

## 5. Criterio de aceptación (propuesta; lo fija el dueño)

- Cero `[SimpleGroup:ERR]` que no se expliquen por la prueba (un `build_blocked` esperado no es error).
- Tras el reinicio de la fase E: mismo número de grupos y miembros que antes; recuentos iguales tras el primer
  recuento.
- `perf save` con 100-120 jugadores: el p95 no pasa de 1,5 veces el máximo sintético (≈290 ms).
- `perf recalibrate`: el máximo no pasa de 1,5 veces el máximo sintético (≈1200 ms), o el dueño acepta el
  tirón medido como precio de SG-25.
- F06: los dos clientes ven la misma lista y los mismos permisos tras cada cambio, sin reconectar.
- Ningún tirón notado por los jugadores que coincida con una línea `perf` por encima de esos valores sin estar
  explicado.

Si falla un umbral de tiempo, el siguiente paso es SG-25 (guardados coalescados o recuento repartido en varios
ticks), no subir el umbral.

## 6. Qué se comprueba sin jugadores (DayZDiag)

1. La calibración de `TickCount` sale positiva y estable en dos arranques, y `perf save`/`perf recalibrate`
   salen con `ms` coherentes.
2. Con el `groups.json` sintético de 120 grupos: repetir F27 con el log nuevo y comparar con §1.
3. #24: soltar y recoger objetos en bucle sin errores nuevos; dos T3 con batería drenan con un único timer.
4. #20: un `"m_Groups": null` explícito arranca en solo lectura (F6); cavar un huerto con el cupo de muebles
   lleno funciona (SG-19).

No se puede comprobar sin jugadores: concurrencia de red, sincronización fuera de la burbuja con dos personas,
FPS del servidor con carga real y la impresión visual.

## 7. Datos que se entregan

- Script log y RPT del servidor de toda la sesión.
- Las líneas `perf` extraídas, con sus horas:
  `Select-String -Path <script log> -Pattern '\[SimpleGroup\] perf '`.
- Tabla de horas UTC de cada fase y de cada tirón notado.
- Copia de `$profile:SimpleGroup/` antes y después.
- Resultado de §5 punto por punto: pasa / no pasa / no medido.

# SPEC F2 — `admin/storage_counts.json`

Estado: **IMPLEMENTADA Y PROBADA** en DayZDiag el 2026-12-11 (§7.1). Las preguntas de §6 las cerró el panel ese mismo día.

Plan 2.0 multiservidor, fase F2: SimpleGroup escribe un fichero nuevo con el recuento, por grupo, de lo
que tiene desplegado en su territorio y de sus vehículos protegidos. El agente del panel lo lee. Regla del
plan: un solo escritor por fichero. Este fichero solo lo escribe SimpleGroup y no toca `groups.json` ni
`vehicles.json`.

## 1. Qué sabe ya SimpleGroup (código de `main` 3331648)

- **Recuento de muebles.** `RecalibrateGroup` (`scripts/4_World/managers/LFPG_GroupManager.c:1905-2017`)
  recorre `GetObjectsAtPosition(flag, m_BuildRadiusMeters)` y clasifica cada entidad con las mismas reglas
  que el camino vivo:
  - excluye las listas A/B (`IsNoBaseRequired`/`IsUnrestricted`, :1952) y `LFPG_IsExcludedFromDeploy` (:1973);
  - cuenta parcelas e invernaderos como «garden» (:1955-1986);
  - cuenta como mueble lo que pasa `LFPG_CountsAsFurniture` (:1988).

  Hoy solo guarda dos contadores (`m_DeployedCount`, `m_GardenPlotCount`) y los nombres localizados
  (`m_DeployedItemNames`, `m_GardenItemNames`, `[NonSerialized]`). No guarda el classname.
- **Cuándo corre.** `RecalibrateCounters` (:2021) recorre todos los grupos al primer tick tras la carga y
  luego cada `m_RecalibrationIntervalSeconds` (por defecto 1800 s, `LFPG_TerritoryConfig.c:235`).
  `QueueRecalibrate(groupID)` lo lanza bajo demanda para un grupo. Solo lo llaman dos sitios:
  - `LFPG_KitQuota.Reconcile`, tras desplegar FenceKit, WatchtowerKit o ShelterKit
    (`scripts/4_World/modded/LFPG_ModdedKits.c:42`);
  - el crafteo de una WoodenCrate dentro de un territorio
    (`scripts/4_World/modded/LFPG_ModdedDropRules.c:171`).

  Crear un grupo o colocar su bandera **no** recalibra. Consecuencia: un grupo recién creado no aparece en
  `storage_counts.json` hasta la siguiente pasada completa (como mucho `m_RecalibrationIntervalSeconds`),
  salvo que antes despliegue uno de esos kits o craftee una WoodenCrate.
- **Tipos de mueble configurados.** `m_FurnitureCountedTypes` por defecto: `WoodenCrate`, `SeaChest`,
  `Barrel_ColorBase` (`LFPG_TerritoryConfig.c:266-268`).
- **Vehículos.** `LFPG_VehicleProtection` guarda por grupo las claves persistentes (`m_Queues`, :45) y, en
  tiempo de ejecución, `m_Bound` (:49), que asocia cada clave al `Transport` vivo que encontró el último
  escaneo. `vehicles.json` solo guarda claves, no modelos.

## 2. Formato

```json
{
  "v": 1,
  "written_at": "2026-12-11T10:00:00Z",
  "scope": "furniture_limit",
  "scan_interval_s": 1800,
  "groups": [
    {
      "group": "grp_...",
      "scanned_at": "2026-12-11T09:59:58Z",
      "deployed_total": 12,
      "garden_total": 2,
      "deployed_by_type": { "Barrel_Green": 3, "SeaChest": 4, "WoodenCrate": 5 },
      "garden_by_type": { "GardenPlot": 2 },
      "vehicles_total": 2,
      "vehicles_by_type": { "OffroadHatchback": 1, "Truck_01_Covered": 1 },
      "vehicles_unbound": 0
    }
  ]
}
```

- **Claves por classname** (`GetType()`), no por categoría. «Bidones», «cofres» o «cajas» los agrupa el
  agente con `IsKindOf` o con una tabla propia. Así el mod no fija una taxonomía que el panel tenga que
  cambiar después con una versión del mod.
- `deployed_total` y `garden_total` son los mismos contadores que aplica el límite del tier. El panel
  puede cuadrar `sum(deployed_by_type) == deployed_total`.
- `vehicles_unbound`: claves de la cola del grupo que ningún escaneo ha encontrado todavía (vehículo sin
  cargar tras el arranque, o desaparecido y pendiente de los fallos que lo dan por perdido). No tienen
  modelo conocido.
- `scope` siempre vale `"furniture_limit"`: solo cuenta lo que entra en el límite del tier (§6.2).
- Sin grupos: `"groups": []`. Un grupo sin bandera, o aún sin escanear, no aparece.
- Escritura atómica: `storage_counts.json.tmp` y luego mover, como `groups.json`. Fichero completo en cada
  escritura, sin históricos.
- El panel debe ignorar claves desconocidas y rechazar `v > 1`.

## 3. Cuándo se recalcula

Sin escaneo nuevo. Se reutiliza el de `RecalibrateGroup`:

1. Durante cada `RecalibrateGroup`, un `map<string,int>` por grupo (`[NonSerialized]` en `LFPG_GroupData`)
   recibe `GetType()` en los mismos puntos donde hoy se inserta el nombre localizado (:1962, :1968, :1984,
   :1993).
2. Al acabar `RecalibrateCounters` (pasada completa) se escribe el fichero una vez.
3. Tras un `QueueRecalibrate` suelto no se escribe al momento: se marca sucio y se escribe en el siguiente
   tick del temporizador que ya existe (`OnAdminQueueTick`, cada `m_AdminQueuePollSeconds`, 5 s por
   defecto), con un mínimo de 60 s entre escrituras. Hoy ese temporizador solo se crea si
   `m_AdminQueueEnabled || m_EventsEnabled` (`LFPG_GroupManager.c:324`); la condición pasa a incluir
   `m_StorageCountsEnabled`.

Consecuencia: los contadores vivos (colocar o recoger un mueble) se actualizan al instante en
`m_DeployedCount`, pero el desglose por tipo puede ir hasta 30 min por detrás. `scanned_at` por grupo lo
deja visible. Si el panel necesita más frescura, se baja `m_RecalibrationIntervalSeconds`, con el coste de
§4.

## 4. Coste

- **Escaneo:** cero adicional. Por entidad contada, un `map.Set` más sobre lo que ya hace la pasada.
- **Vehículos:** lectura de `m_Bound`, `GetType()` por clave enlazada. Sin escaneo.
- **Escritura:** una vez por pasada (30 min por defecto). Tamaño estimado: unos 40 bytes por tipo
  distinto; con 100 grupos y 15 tipos cada uno, unos 60 KB. Se escribe por trozos como el registro de eventos.
- **Coste que ya existe y no cambia:** la pasada completa es síncrona, un `GetObjectsAtPosition` de radio
  `m_BuildRadiusMeters` (30 m) por grupo en el mismo frame. Medirlo en DayZDiag con muchos grupos queda
  fuera de esta spec.

## 5. Configuración

- Campo nuevo `bool m_StorageCountsEnabled`, por defecto `false`. Config v10 → v11, con fusión de claves
  como las anteriores.
- Mientras está a `false` no se construye el mapa por tipo ni se escribe nada.
- Va con su propio flag y no con `m_AdminQueueEnabled`, porque en F3 la cola no de grupos sale al puente y
  ese flag puede desaparecer.

## 6. Choques con el plan 2.0 (resueltos por el panel el 2026-12-11)

Decisión: recuento por classname; el agente o el central tiene una tabla editable que agrupa classnames
(«bidones», «cajas T1-T3», «cofres»). El mod no fija taxonomía y no duplica el tier de la bandera. Para la
F2 basta con lo que entra en el límite, rotulado con `scope: "furniture_limit"`; todo el radio sería otro
recorrido en otra fase.

1. **«Cajas por tier».** SimpleGroup no tiene cajas con tier: las únicas clases con tier son las banderas
   y los kits (`config.cpp`). Si «tier» es el de la bandera del grupo, el agente ya lo tiene en
   `groups.json` (`m_Tier`, `LFPG_GroupData.c:51`). Si son cajas de otro mod, el recuento por classname las incluye y el
   agente las clasifica. Hay que confirmarlo.
2. **Qué cuenta.** El recuento sigue las reglas del límite (`LFPG_CountsAsFurniture`). Lo que está en las
   listas A/B o excluido (`m_FurnitureExcludedTypes`) no aparece aunque esté en el territorio. Si el
   panel quiere todos los contenedores del radio, se necesita un recorrido distinto.
3. **Modelo de vehículo.** Solo se conoce para los vehículos enlazados en esta sesión (`m_Bound`). Antes
   del primer escaneo, o para uno perdido, va a `vehicles_unbound`. La primera escritura, al primer tick
   tras arrancar, puede salir antes del primer escaneo de vehículos: hasta la siguiente escritura, todos
   los vehículos aparecen como `vehicles_unbound`.
4. **Ruta.** `$profile:SimpleGroup/admin/storage_counts.json`, como pide el plan. `admin/` hoy es la
   carpeta de la cola. En F3 esa cola pasa al puente, pero este fichero sigue en SimpleGroup.

## 7. Pruebas previstas

- Linter `dayz-script-validator`: 0 errores, comparado con la base.
- DayZDiag, solo servidor, con el OK del dueño:
  - con el flag a `false`, no se crea el fichero;
  - con `true`, el fichero aparece tras la pasada inicial y el panel lo parsea;
  - `sum(deployed_by_type) == deployed_total`;
  - un vehículo protegido aparece con su modelo.

### 7.1 Resultado (2026-12-11, DayZDiag 1.30)

- Compilación: `script_errors=0` y `missing_files=0`, sin `SCRIPT (E)` en la partida.
- Flag ausente (config v7 migrada a v11): log `Storage counts: disabled`. La pasada completa no crea el
  fichero.
- Flag a `true`, con `m_RecalibrationIntervalSeconds` a 60 solo para la prueba. Se colocó una bandera T1
  con su kit y en la zona aparecieron un SeaChest, un Barrel_Green, una WoodenCrate y un OffroadHatchback.
  - 1.ª pasada: `deployed_by_type` {SeaChest:1, Barrel_Green:1, WoodenCrate:1}, que suma 3, igual a
    `deployed_total`. Todavía sin vehículo en la cola: `vehicles_total` 0. Se excluyó el grupo sin bandera
    y no quedó `.tmp`.
  - 2.ª pasada: `vehicles_by_type` {OffroadHatchback:1}.
  - Tras borrar los cuatro objetos: `deployed_total` 0, `vehicles_total` 1 y `vehicles_unbound` 1 (la
    clave sigue en la cola hasta que se da por perdida).
- No probado: un fallo de escritura del fichero (error de disco), muchos grupos (coste de la pasada) y la
  escritura por `QueueRecalibrate` suelto con el hueco de 60 s.

## 8. Implementación

- `LFPG_TerritoryConfig.c`: `LFPG_CONFIG_VERSION` 11, `m_StorageCountsEnabled` (por defecto `false`) con
  fusión de clave, `GetStorageCountsPath()` y `GetStorageCountsTmpPath()`.
- `LFPG_GroupData.c`: `[NonSerialized]` `m_DeployedTypeCounts`, `m_GardenTypeCounts` y `m_TypeScanAt`.
- `LFPG_GroupManager.c`:
  - `RecalibrateGroup` rellena los mapas solo con el flag activo;
  - `RecalibrateCounters` escribe al terminar la pasada;
  - `OnAdminQueueTick` escribe lo pendiente con un hueco mínimo de 60 s (`LFPG_STORAGE_COUNTS_MIN_GAP_MS`);
  - `WriteStorageCounts()` hace `.tmp` y promoción con `CopyFile`, y registra un solo error hasta el
    siguiente éxito.
- `LFPG_VehicleProtection.c`: `CountGroupVehicles(groupID, byType, out unbound)` sobre `m_Queues` y `m_Bound`.

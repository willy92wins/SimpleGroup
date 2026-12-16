# Bandera T1 · Modelos para la compilación

Referencia de SimpleGroup del 16 de diciembre de 2026. El [repositorio](../.gitignore#L1-L3) excluye `data/` y los paquetes compilados. La [ficha de T2 y T3](T2-T3-MODELS.md) corresponde al mismo PBO.

## Archivos fuente

Las rutas parten de la raíz del mod, junto a `config.cpp`. El kit tiene su propio modelo. La bandera instalada y la vista previa comparten geometría, pero necesitan archivos separados porque usan capas físicas diferentes.

| Uso | Clase | Ruta del P3D editable (MLOD) | Bytes |
|---|---|---|---:|
| Kit en mano o en el suelo | [`LFPG_FlagKit_T1`](../config.cpp#L118-L124) | `data/T1/T1_FlagKit.p3d` | 735.772 |
| Vista previa del kit | [`LFPG_Flag_T1_Placing`](../config.cpp#L153-L158) | `data/T1/T1_Flagpole_Placing.p3d` | 2.870.160 |
| Bandera instalada | [`LFPG_Flag_T1`](../config.cpp#L213-L218) | `data/T1/T1_Flagpole.p3d` | 2.870.160 |

Ejecuta este bloque de PowerShell desde la raíz del mod con los tres P3D presentes. Se detiene si falta alguno o si su huella SHA-256 difiere.

```powershell
$sha256T1 = [ordered]@{
    'data/T1/T1_FlagKit.p3d'          = 'a0ce30559e7c6ce56f026ab5285a33f36c033a08979031cbb3f7d9999335da43'
    'data/T1/T1_Flagpole_Placing.p3d' = '1a468a35600fdd62bb715f94c89b3d992582cdc0cadbb04992f5782fc9c32cfa'
    'data/T1/T1_Flagpole.p3d'         = '1a468a35600fdd62bb715f94c89b3d992582cdc0cadbb04992f5782fc9c32cfa'
}
foreach ($rutaT1 in $sha256T1.Keys) {
    $huellaT1 = Get-FileHash -LiteralPath $rutaT1 -Algorithm SHA256 -ErrorAction Stop
    if ($huellaT1.Hash -ne $sha256T1[$rutaT1]) {
        throw "El SHA-256 de $rutaT1 difiere del esperado."
    }
    $huellaT1
}
```

## Modelos compilados

Las huellas de los P3D binarizados (ODOL) y del PBO identifican esta compilación concreta. Pueden variar al recompilar.

| P3D en `data/T1/` | SHA-256 del ODOL |
|---|---|
| `T1_FlagKit.p3d` | `0de688cda89c62a9da79787fcf5e978ec3d7bf339501fdd0bd0ab73792a4ab52` |
| `T1_Flagpole_Placing.p3d` | `52212bebf1a378dc8c876eb9c0113bca1ad6e754813ee978cb49fccc5cce29ad` |
| `T1_Flagpole.p3d` | `0a56ff96770f685ae229cccac338ba9b4c08056221d8ebe0f51486879534dcc3` |

El SHA-256 de `SimpleGroup.pbo` es `b17759b1d034c59b432f8d7eb2228b88c40bf80f2d9d479dca4216f113f3e90a`.

## Colocación y geometría

El palo del kit, la vista previa y la T1 mide 91,898 cm en todos los niveles visuales, igual que el `LongWoodenStick` de DayZ. El kit usa su [perfil de agarre](../scripts/4_World/modded/LFPG_ModdedItemRegisterCallbacks.c#L14). El [holograma](../model.cfg#L59-L60) usa la misma malla en posición izada desde el primer fotograma, sin esqueleto ni animación. Al confirmar la posición, el [servidor crea la T1](../scripts/4_World/entities/LFPG_FlagKit_T1.c#L125) con el trapo y la tierra. En la bandera instalada, el trapo [se desplaza por el palo](../scripts/4_World/entities/LFPG_FlagBase.c#L546-L554). En la posición más baja queda al menos 10 mm por encima del montículo.

La malla del palo es propia. Se estrecha hacia la punta, tiene tres ramas cortadas y usa el material `DZ/gear/crafting/data/wooden_stick.rvmat` de DayZ. En 23 secciones del nivel de mayor detalle alejadas de las ramas, el diámetro medio es de 19,14 mm frente a 18,93 mm del palo largo vanilla. La desviación máxima en los dos ejes es de 0,63 mm. El origen del kit se sitúa a 33,57 cm del extremo inferior para mantener el agarre al fabricar el kit. En el modelo instalado se ajustaron el trapo y el eje de traslación. Se comprobó el contacto en 41 posiciones de la animación.

| Modelo | Nivel visual | Triángulos totales | Triángulos de tierra |
|---|---:|---:|---:|
| Kit | 0 | 2.874 | 0 |
| Kit | 2 | 800 | 0 |
| T1 y vista previa | 0 | 10.886 | 100 |
| T1 y vista previa | 1 | 2.698 | 50 |
| T1 y vista previa | 4 | 716 | 26 |

El montículo comparte la malla de primer plano con la T2, ajustada a la escala de cada base. Tiene un contorno irregular y tres terrones. Usa `soil_cultivated_co.paa` y `soil_cultivated.rvmat` de `DZ/gear/cultivation/data/`, los mismos recursos que `GardenPlot`. En el modelo compilado, la tierra cubre todo el borde inferior del palo con un mínimo de 10,75 mm. Las coordenadas de la textura quedan en la zona opaca de sus ocho niveles de resolución.

Se compararon los siete niveles del modelo compilado con la T1 en posición izada. Coinciden los vértices, las caras y las coordenadas UV. Queda pendiente comprobar en DayZ el primer fotograma de la vista previa.

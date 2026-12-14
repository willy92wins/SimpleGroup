# Bandera T1 · Modelos para la compilación

Referencia de SimpleGroup del 14 de diciembre de 2026 con el código de [`d4af156`](https://github.com/willy92wins/SimpleGroup/commit/d4af156dceadc6feff2c4f69d590c648fc2b1e17). El [repositorio](../.gitignore#L1-L3) excluye `data/` y los paquetes compilados. La [ficha de T2 y T3](T2-T3-MODELS.md) corresponde al mismo PBO.

## Archivos fuente

Las rutas parten de la raíz del mod, junto a `config.cpp`. El kit tiene su propio modelo. La bandera instalada y la vista previa comparten geometría, pero necesitan archivos separados porque usan capas físicas diferentes.

| Uso | Clase | Ruta del P3D editable (MLOD) | Bytes |
|---|---|---|---:|
| Kit en mano o en el suelo | [`LFPG_FlagKit_T1`](../config.cpp#L104-L110) | `data/T1/T1_FlagKit.p3d` | 669.876 |
| Vista previa del kit | [`LFPG_Flag_T1_Placing`](../config.cpp#L139-L144) | `data/T1/T1_Flagpole_Placing.p3d` | 2.802.164 |
| Bandera instalada | [`LFPG_Flag_T1`](../config.cpp#L219-L224) | `data/T1/T1_Flagpole.p3d` | 2.802.164 |

Ejecuta este bloque de PowerShell desde la raíz del mod con los tres P3D presentes. Se detiene si falta alguno o si su huella SHA-256 difiere.

```powershell
$sha256T1 = [ordered]@{
    'data/T1/T1_FlagKit.p3d'          = '72629ebb0d101bfa5db02965714cd22f9533a92c1c7673d562720d1c33b2646f'
    'data/T1/T1_Flagpole_Placing.p3d' = '886fd43dcdfe43e60aac83a00068776d9bba2488538e5cb05a35744affc9a1ce'
    'data/T1/T1_Flagpole.p3d'         = '886fd43dcdfe43e60aac83a00068776d9bba2488538e5cb05a35744affc9a1ce'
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
| `T1_FlagKit.p3d` | `d7ff6f37ec093d870b988ba4bb09371941dcfeba28f381fdd4f59c2e69d6ae51` |
| `T1_Flagpole_Placing.p3d` | `87ba3d56402135e6b3579fd3da9bfb0d09b8fa1c3cfa28065c4af143e7720bc4` |
| `T1_Flagpole.p3d` | `7b898eaedff03cf76714b95816307b6b5fa48695cab0911912db1ffbc8c7f0c3` |

El SHA-256 de `SimpleGroup.pbo` es `415661676810744c7412d68ade61d359a850b2f3af2d65022f89991d9dddf9ab`.

## Geometría y materiales

El palo mide 157,005 cm en el kit, la vista previa y la bandera instalada. La medida corresponde a la selección `t1_stick` de todos los niveles visuales de los ODOL. El kit tiene 2.688 y 840 triángulos en los niveles 0 y 2.

La bandera y su proyección tienen 10.640, 2.728 y 880 triángulos en los niveles 0, 1 y 4. En cada nivel, el montículo `T1_Dirt` aporta 40 triángulos. Es una malla propia con el relieve de un hoyo de cultivo invertido. Usa la textura `soil_cultivated_co.paa` y el material `soil_cultivated.rvmat` del `GardenPlot` de DayZ. Ambos se leen de `dz\gear\cultivation\data` en el juego.

## Prueba anterior en DayZDiag

La prueba de agarre en Chernarus corresponde al [kit anterior de 67,2 cm](https://github.com/willy92wins/SimpleGroup/blob/d4af156dceadc6feff2c4f69d590c648fc2b1e17/docs/T1-MODELS.md). Con ese kit se comprobó el modelo en el suelo y en la mano del personaje. Se abrió la vista previa y se canceló sin crear un territorio. Con una bandera de prueba se verificaron las fases 0, 0,5 y 1 de [`flag_mast`](../model.cfg#L35-L58). En suelo plano se ve el montículo en contacto con el terreno y el trapo queda por encima de la tierra al bajar la bandera.

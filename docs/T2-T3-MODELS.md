# Banderas T2 y T3 · Modelos y texturas para la compilación

Referencia de SimpleGroup del 16 de diciembre de 2026. El [repositorio](../.gitignore#L1-L3) excluye `data/` y los paquetes compilados. La [ficha de T1](T1-MODELS.md) corresponde al mismo PBO.

## Archivos fuente

Las rutas parten de la raíz del mod, junto a `config.cpp`. Los recuentos corresponden al nivel visual 0. Incluyen los troncos vanilla y excluyen los triángulos de anclaje, la bandera y la batería opcionales.

| Clase | Ruta del P3D editable (MLOD) | Bytes | Triángulos |
|---|---|---:|---:|
| [`LFPG_Flag_T2`](../config.cpp#L256-L261) | `data/T2/T2_Flagpole.p3d` | 92.540 | 814 |
| [`LFPG_Flag_T3`](../config.cpp#L292-L297) | `data/T3/T3_Flagpole.p3d` | 3.217.350 | 18.294 |
| [`LFPG_Flag_T3_Electric`](../config.cpp#L331-L334) | `data/T3/T3_Electric_Flagpole.p3d` | 3.797.763 | 21.856 |

## Materiales de DayZ

Las tres banderas usan referencias a los materiales instalados con el juego. Cada P3D indica el color y el RVMAT de cada pieza. El RVMAT aporta el relieve y los reflejos. El PBO no incluye copias de estas texturas de DayZ.

| Pieza | Variante | Color y material |
|---|---|---|
| Chapas onduladas | T3 y T3 eléctrica | `DZ/gear/consumables/data/metalsheets_co.paa` y `metalsheets.rvmat` de `MetalPlate` |
| Cabezas de clavo | Ambas T3 | `DZ/gear/consumables/data/pile_of_nails_co.paa` y `pile of nails.rvmat` de `Nails_Loose_10` |
| Anillas de la cuerda | T2 y ambas T3 | `DZ/gear/tools/data/metal_pipe_co.paa` y `metal_pipe.rvmat` |
| Pivote superior y su base | T3 y T3 eléctrica | `DZ/gear/tools/data/metal_pipe_co.paa` y `metal_pipe.rvmat` |
| Aros del tronco | T2 y ambas T3 | `DZ/gear/tools/data/metal_pipe_co.paa` y `metal_pipe.rvmat` |

Se verificaron los mapas y las etapas del material de los P3D compilados frente a `Single_Metal_Sheet.p3d`, `nails_loose_10.p3d` y `metal_pipe.p3d` del juego. En la T3 eléctrica, la caja y los cables conservan sus materiales.

## Aros del tronco

El aro de la T2 y los cuatro aros de cada T3 usan desde el 17 de diciembre de 2026 el mismo `metal_pipe` que el pivote y las anillas, para que todo el metal de la bandera se vea igual. Solo cambió el material de esas caras (84 en la T2 y 336 en cada T3); la geometría y las UV son las mismas. Los ficheros `sg_bands` de la tabla siguen en `data/Textures/additives/metal/`, pero ningún modelo los usa ya.

| Archivo | Uso | Bytes |
|---|---|---:|
| `sg_bands_co.paa` | Color del acero, desgaste y óxido | 151.222 |
| `sg_bands_nohq.paa` | Relieve de la superficie | 321.029 |
| `sg_bands_smdi.paa` | Intensidad y brillo de los reflejos | 135.618 |
| `sg_bands.rvmat` | Material que enlaza los mapas de normales y reflejos | 1.545 |

## Verificación de las fuentes

Ejecuta este bloque de PowerShell desde la raíz del mod con los siete archivos presentes. Se detiene si falta alguno o si su huella SHA-256 difiere.

```powershell
$sha256T2T3 = [ordered]@{
    'data/T2/T2_Flagpole.p3d'                         = '5417c86731f1d107e07e7dd79736681751bc912859acf508b152c3061cdb9def'
    'data/T3/T3_Flagpole.p3d'                         = 'a824d1aae133ee894a4cb84b5c04059d4fb73a68534f9d9f344e14213110cc01'
    'data/T3/T3_Electric_Flagpole.p3d'                = '7c16033cb6983840a30608c4b5a0d24620831dc64128160a6034b9f2191321b1'
    'data/Textures/additives/metal/sg_bands_co.paa'   = 'fb1d6d38098137a60321349333165566d2cf62503f4e108d35ec0d9ce4991aec'
    'data/Textures/additives/metal/sg_bands_nohq.paa' = '96623fb87efbefecf8f082d65042e1fcb2577dd95903b23f784d45c8b35aa8a8'
    'data/Textures/additives/metal/sg_bands_smdi.paa' = '6f270a94a3218b65b5ccc3ab8bee2d72e2ba57633b0d25bf0a9b12cb9361fc9a'
    'data/Textures/additives/metal/sg_bands.rvmat'    = '3279d264593561051ab3daa67284a1086ad1df1bdd4eb24b75f1ea28219aba88'
}
foreach ($rutaT2T3 in $sha256T2T3.Keys) {
    $huellaT2T3 = Get-FileHash -LiteralPath $rutaT2T3 -Algorithm SHA256 -ErrorAction Stop
    if ($huellaT2T3.Hash -ne $sha256T2T3[$rutaT2T3]) {
        throw "El SHA-256 de $rutaT2T3 difiere del esperado."
    }
    $huellaT2T3
}
```

## Modelos compilados

Las huellas de los P3D binarizados (ODOL) y del PBO identifican esta compilación concreta. Pueden variar al recompilar.

| P3D en el PBO | SHA-256 del ODOL |
|---|---|
| `data/T2/T2_Flagpole.p3d` | `5ac3d6e7c3e393f984c5f22cdac1498f06997672e7f6b9a4092cc5643a99eb12` |
| `data/T3/T3_Flagpole.p3d` | `5e25191e820ccb7dd2c6976f5df8de3e4a44ee1fc066d92c66d5c8a984615495` |
| `data/T3/T3_Electric_Flagpole.p3d` | `b4bd027fb069180aa665925a0cd33d3857d336c0215215232cbfc8b448ba6e73` |

El SHA-256 de `SimpleGroup.pbo` es `b17759b1d034c59b432f8d7eb2228b88c40bf80f2d9d479dca4216f113f3e90a`.

## Geometría y materiales

La T2 usa un tronco y cada T3 usa tres tramos del modelo `DZ/gear/camping/proxies/territory_flag_base.p3d`, a escala original. Las uniones de la T3 quedan bajo dos de los aros. El solape mínimo es de 8,09 mm en el nivel de mayor detalle.

Los tres tablones se estrechan solo en su extremo superior, por encima de las chapas. Los cantos exteriores se desplazan hacia el tronco entre 22 y 32 mm. Los doce vértices que apoyan en el suelo se mantienen. Se midieron 625 puntos por corte en cada uno de los cinco niveles de detalle del tronco. La cobertura mínima fue de 2,7 mm.

Se mantienen las piedras. La T2 comparte el montículo de 100 triángulos de la T1, con la escala ajustada al tronco y el material de tierra cultivada de DayZ. La tierra cubre todo el perímetro inferior del tronco con un mínimo de 28,08 mm. La eléctrica conserva el anclaje y los cables de la batería.

En ambas T3, la tela desciende 2,103 m. El borde sujeto a la cuerda termina 16,2 mm por encima del aro inferior. Se comprobó su contacto con la cuerda en 401 alturas. La longitud del eje se define en los dos puntos `flag_mast_axis` del nivel de memoria. El estado lógico de izado sigue recorriendo el intervalo completo.

Las chapas mantienen 2 mm de separación entre las caras interior y exterior. Los tres tramos delanteros de la tira superior comparten los bordes de unión y las coordenadas de textura. Las 32 cabezas de clavo de cada T3 usan las cuatro zonas de cabeza del mapa vanilla y el canto usa su propia franja.

Se comprobaron los ODOL en el PBO y se revisaron las vistas en Blender. Esta revisión queda pendiente de prueba en DayZ.

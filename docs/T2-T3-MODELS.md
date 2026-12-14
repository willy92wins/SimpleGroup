# Banderas T2 y T3 · Modelos y texturas para la compilación

Referencia de SimpleGroup del 14 de diciembre de 2026 con el código de [`d4af156`](https://github.com/willy92wins/SimpleGroup/commit/d4af156dceadc6feff2c4f69d590c648fc2b1e17). El [repositorio](../.gitignore#L1-L3) excluye `data/` y los paquetes compilados. La [ficha de T1](T1-MODELS.md) corresponde al mismo PBO.

## Archivos fuente

Las rutas parten de la raíz del mod, junto a `config.cpp`. Los recuentos de triángulos corresponden al nivel visual 0 de los modelos compilados.

| Clase | Ruta del P3D editable (MLOD) | Bytes | Triángulos |
|---|---|---:|---:|
| [`LFPG_Flag_T2`](../config.cpp#L251-L256) | `data/T2/T2_Flagpole.p3d` | 117.223 | 820 |
| [`LFPG_Flag_T3`](../config.cpp#L286-L291) | `data/T3/T3_Flagpole.p3d` | 3.351.265 | 18.017 |
| [`LFPG_Flag_T3_Electric`](../config.cpp#L315-L318) | `data/T3/T3_Electric_Flagpole.p3d` | 3.896.725 | 21.580 |

El material `sg_bands.rvmat` se aplica a los aros de las tres banderas y a los flejes de las dos T3. Los cuatro archivos se encuentran en `data/Textures/additives/metal/` y se empaquetan sin cambios en el PBO.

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
    'data/T2/T2_Flagpole.p3d'                         = '32472d6c20320f38b5d3917d182ba9d0fa6c1ad97b5c4c409a879fa054e63243'
    'data/T3/T3_Flagpole.p3d'                         = 'a9ddf079cf3bebd1aa4fb2a7070619e79e6ca993f4815178075c777b5db418c4'
    'data/T3/T3_Electric_Flagpole.p3d'                = 'b86f9ba4006e8053165e4cf0128abd7ff135243bc22c4366c266be3c021f3fce'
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
| `data/T2/T2_Flagpole.p3d` | `9947220c9f10c1e40fd5a3461675a5efcb76125b6c088e01d73ab14cb5f46ca4` |
| `data/T3/T3_Flagpole.p3d` | `17e7b8e85e0714bce3f31770b9a2aa8a2fe3b3bb737a960c958b38f11dcbfe5f` |
| `data/T3/T3_Electric_Flagpole.p3d` | `812a6769c3dbdb34254c84e80eedf2ec6f2f08dc2f4279bc809a23cd56936118` |

El SHA-256 de `SimpleGroup.pbo` es `415661676810744c7412d68ade61d359a850b2f3af2d65022f89991d9dddf9ab`.

## Geometría y materiales

En cada T3, las 17 piedras de la fila inferior apoyan sobre el mismo plano que los tablones. Antes lo hacían 5 y el hueco máximo era de 56,8 mm. El ajuste conserva la posición de los tablones y el número de triángulos.

Los aros de la T2 y de ambas T3 llevan acero envejecido. En las T3 también se sustituyó la textura de chapa ondulada de los flejes. Se comprobaron la geometría y el material en los ODOL del PBO y se compararon los renders en Blender. Esta revisión no incluyó una prueba en DayZ.

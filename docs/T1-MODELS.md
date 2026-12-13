# Bandera T1 · Modelos para la compilación

Referencia comprobada en DayZDiag el 13 de diciembre de 2026 con el código de [`ecbd1ca`](https://github.com/willy92wins/SimpleGroup/commit/ecbd1ca981afd03560153b0e08dd498e7a205079). El [repositorio](../.gitignore#L1-L3) excluye los modelos y los paquetes compilados.

## Archivos fuente

Las rutas parten de la raíz del mod, junto a `config.cpp`. Los dos P3D editables (MLOD) tienen el mismo contenido. Conserva ambos archivos con nombres distintos porque la bandera y su proyección usan capas físicas diferentes.

| Uso | Clase | Ruta |
|---|---|---|
| Bandera instalada | [`LFPG_Flag_T1`](../config.cpp#L219-L224) | `data/T1/T1_Flagpole.p3d` |
| Vista previa del kit | [`LFPG_Flag_T1_Placing`](../config.cpp#L139-L144) | `data/T1/T1_Flagpole_Placing.p3d` |

Cada archivo mide **2.795.612 bytes**. El siguiente bloque comprueba la huella SHA-256 de los dos desde la raíz del mod en PowerShell. Se detiene si falta alguno o si su contenido difiere.

```powershell
$sha256T1 = 'c8178288d5535e72df7c2fc7c48cc0c5d4c1df4940295cf63b9a15beb256dadc'
foreach ($rutaT1 in 'data/T1/T1_Flagpole.p3d', 'data/T1/T1_Flagpole_Placing.p3d') {
    $huellaT1 = Get-FileHash -LiteralPath $rutaT1 -Algorithm SHA256 -ErrorAction Stop
    if ($huellaT1.Hash -ne $sha256T1) {
        throw "El SHA-256 de $rutaT1 difiere del esperado."
    }
    $huellaT1
}
```

## Modelos compilados

La tabla identifica los archivos binarizados (ODOL) dentro del `SimpleGroup.pbo` probado. Estas huellas corresponden a esa compilación concreta y pueden variar al recompilar.

| P3D en `data/T1/` | SHA-256 del ODOL |
|---|---|
| `T1_Flagpole.p3d` | `9a7199d146f3d1f85f36ba8616b2649175bb140adc3f56751eefdb4c7b9b0975` |
| `T1_Flagpole_Placing.p3d` | `f744fa38aa1b3f102ecb7cd558c2bb5145a79ae5ec39082afc37c0d3858edc9e` |

El SHA-256 del PBO probado es `b41bfcc44213c5f7cbb7dba54774a16467e211fd7127cbbacf97c159524c7635`.

## Comprobación visual

El montículo `T1_Dirt` usa 40 triángulos en cada nivel visual y la textura de DayZ `dz\structures\data\dirt\ground_01_co.paa`. La T1 completa tiene 10.640, 2.728 y 880 triángulos en los niveles 0, 1 y 4, respectivamente.

En Chernarus se comprobó que la tierra cubre el pie del palo y que el trapo queda separado del montículo al bajar la bandera. Se verificaron las fases 0, 0,5 y 1 de [`flag_mast`](../model.cfg#L35-L58) y se abrió y canceló la vista previa con el kit T1.

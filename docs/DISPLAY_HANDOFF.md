# Pantalla heredada y Orange State

El GOP propio utiliza el framebuffer reservado que entrega LK. En el intento
35 el aviso Orange State seguía visible sobre Windows. En el diagnóstico
[BURST v2](#comprobación-en-el-cph2205) se confirmó que EDK2 puede retirar
la capa heredada y mantener la principal en el teléfono.

## Sonda de lectura SEC (36)

`NATIVE_DISPLAY_PROBE=1` selecciona una variante corta separada de las sondas
de entrada/MMU y de los laboratorios SD, ACPI y CPU. Antes de leer registros
comprueba el binding vivo de MMSYS y los tres bancos OVL: compatibles, recursos
exactos de 4 KiB, estado habilitado, celdas de dirección/tamaño y traducción
identidad del bus. Omite bancos con reloj apagado y capas deshabilitadas.
No desreferencia las direcciones de las superficies ni escribe registros de
pantalla. Tras mostrar los datos solicita reset PSCI a los diez segundos;
no entra en DXE, la Shell, SD ni Windows. El reset no es un rescate garantizado
ante una excepción o bloqueo del bus.

Los contratos de registros y relojes se investigaron en la revisión fijada de
OPPO: [registros OVL](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/0e1e01b9fb281b02d1f50f12ea475d881f3fafd5/drivers/misc/mediatek/video/mt6779/dispsys/ddp_reg_ovl.h),
[recursos de pantalla](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/0e1e01b9fb281b02d1f50f12ea475d881f3fafd5/drivers/misc/mediatek/video/mt6779/dispsys/ddp_info.c)
y [relojes MMSYS](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/0e1e01b9fb281b02d1f50f12ea475d881f3fafd5/drivers/clk/mediatek/clk-mt6779-mm.c).
El lector, las comprobaciones y los modelos de prueba son código propio.

![Lectura física de superficies de pantalla](images/native-display-profile-probe-36.jpg)

La [foto revisada](../evidence/display-profile-probe-36-photo.json) confirma
perfil correcto, EL1 y dos bancos activos. La transcripción seleccionada es:

| Banco/capa | Dirección | Control | Pitch | Tamaño | Desplazamiento |
| --- | --- | --- | --- | --- | --- |
| OVL0 L1 | `0x76f16000` | `0x000021ff` | `0x21ff10e0` | `0x09600438` | `0` |
| OVL0_2L L0 (GOP) | `0x76520000` | `0x000031ff` | `0x21ff1100` | `0x09600438` | `0` |

OVL0 declara `SRC=0x12` y OVL0_2L `SRC=1`; ambos tienen `EXT=0`,
`PATH=0x07000001` y `ROI=0x09600438`. El tercer banco tiene el reloj apagado
y no fue leído. El valor hexadecimal completo de CG no se acepta como
transcripción verificada. La imagen identifica las superficies; no prueba qué
píxeles contiene cada una ni que Orange State haya desaparecido.

La entrada se solicitó con batería al 100 %. ADB detectó Android completo con
motivo `reboot` a los 118,643 segundos desde el informe de entrada; ese tiempo
incluye LK, la sonda y Android, y no mide los diez segundos de espera del código.
Después se restauró el recovery original y se comprobó Android al 100 %.
La tarjeta conservó sus archivos originales durante esta fase.
Véase [la validación física y de PC](../evidence/display-profile-probe-36-validation.json).

## Limpieza condicionada y resultado físico (37)

La implementación de la variante 37 vuelve a leer y comprobar la configuración
observada. Solo si coincide intenta cambiar `OVL0 SRC_CON` de `0x12` a `0x10`:
deshabilita L1 y conserva la entrada LC, así como todos los registros de la
superficie GOP. Comprueba el valor inmediatamente antes y después de escribir.
No cambia direcciones de framebuffer, pitch, formatos, relojes, temporización,
memoria de píxeles, almacenamiento ni estado de bloqueo del bootloader.

Solo se selecciona en el laboratorio de arranque SD; la sonda de lectura sigue
sin escrituras de pantalla. Los modelos de PC rechazan perfiles diferentes,
fallos de lectura, cambios concurrentes y errores de escritura/readback. La
compilación de la variante 37 no prueba el efecto visual. Véase
[la preparación de PC](../evidence/display-clean-boot-lab-37-host-validation.json).

![Resultado físico de Windows del intento 37](images/native-display-clean-boot-lab-37-bugcheck.jpg)

La [foto del intento 37](../evidence/display-clean-boot-lab-37-photo.json) muestra
`SYSTEM_PTE_MISUSE`; parte del aviso amarillo heredado sigue visible en el borde
inferior y el propietario confirma que Orange State persistió. No se capturó
`DISPLAY HANDOFF CLEAN`, por lo que no se sabe si se aplicó la escritura o
si el perfil se rechazó. No se da por eliminada la capa.

El medio oficial WinPE es el mismo del 35, con sus 89 archivos comprobados en la
tarjeta antes del intento. La variante de firmware es diferente; que cambie
el nombre del bugcheck no identifica su causa. No hay cuatro parámetros
numéricos, pila ni volcado para atribuir el fallo a una PTE, un controlador o
la GPU. ADB detectó Android con motivo `PowerKey` a los 537,432 segundos
desde el informe de entrada, después de que el propietario anunciara el
reinicio forzado; el intervalo incluye toda la espera y no mide el arranque
de Windows. Después se restauró el recovery original y se comprobaron por
SHA-256 los 681 archivos originales de la tarjeta; Android quedó al 100 %.
El medio oficial de prueba se conserva separado. Véase [el resultado físico y la restauración](../evidence/display-clean-boot-lab-37-validation.json).

## Entrega de pantalla al entrar en EDK2

En BURST el aviso heredado cubrió parte de `RUN L` y los tiempos de `CTRL`.
La variante de lectura nunca pasaba por la limpieza del intento 37. La Shell
también quedaba fuera de esa ruta. Además, el filtro anterior exigía el valor
completo de `L_PITCH` y una única variante de control de la superficie principal.

La referencia física de [BloodRose, kernel 17](https://github.com/h0nda1337/bloodrose-cph2205/blob/4478cc85f62c22d146e6702debb10cdec03e7d59/proof/verified-milestones-2026-12-21.json#L333-L355)
en CPH2205 documenta el logo limpio y cero píxeles modificados en la segunda
superficie. Se revisaron [los formatos observados](https://github.com/h0nda1337/bloodrose-cph2205/blob/4478cc85f62c22d146e6702debb10cdec03e7d59/diagnostics/bringup-2026-12-21/kernel-reference/cph2205-display-takeover-03/profile.h#L54-L99)
y [la segunda comprobación](https://github.com/h0nda1337/bloodrose-cph2205/blob/4478cc85f62c22d146e6702debb10cdec03e7d59/diagnostics/bringup-2026-12-21/kernel-reference/cph2205-display-takeover-03/control.h#L139-L154).
La implementación SEC es propia. Los
[bits de selección de fuentes](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/0e1e01b9fb281b02d1f50f12ea475d881f3fafd5/drivers/misc/mediatek/video/mt6779/dispsys/ddp_reg_ovl.h#L109-L115) y el
[campo de bytes por línea](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/0e1e01b9fb281b02d1f50f12ea475d881f3fafd5/drivers/misc/mediatek/video/mt6779/dispsys/ddp_reg_ovl.h#L149-L158) corresponden al contrato MT6779.

### Qué cambia

1. LK presenta su aviso normalmente. Tras validar el arranque, SEC comprueba la
   reserva que cubre las dos superficies, el FDT, los relojes y las capas
   activas. La Shell y las variantes SD hacen esta entrega antes de DXE.
   Las sondas aisladas de entrada, MMU, pantalla, inventario, memoria, ACPI y
   CPU conservan su comportamiento de observación de pantalla.
2. Se aceptan los dos controles conocidos de la principal, `0x21ff` y
   `0x31ff`, y exactamente 4352 bytes por línea en los 16 bits bajos. Los
   bits superiores también deben permanecer constantes. El resto del perfil
   activo se coteja con la observación 36. Se comprueba dos veces y se vuelve
   a leer el registro de fuentes justo antes de cambiarlo.
3. Solo se permite escribir `0x10` en `0x1400802c` si se leyó `0x12`. Esto retira
   L1 y mantiene LC. Si L1 ya está desactivada se comprueba el estado sin
   escribir. Se lee el resultado de inmediato y se verifica el perfil restante
   tras 40 ms. Cualquier discrepancia detiene la operación, sin reintentos.
   La rutina no lee ni escribe la memoria de píxeles, ni modifica LK, el
   estado de bloqueo, los relojes o las direcciones del panel.
4. `DISPLAY HANDOFF` y `GOP CTRL` sobreviven a la limpieza del registro antes
   de la prueba SD. `WRITE` indica que se intentó escribir y `STABLE` que el
   perfil seguía siendo el esperado en la segunda comprobación. Si falta esa
   confirmación, el informe SD reserva las filas 54 a 59 para que el aviso
   heredado no tape resultados. La prueba visual sigue siendo independiente.

### Comprobación en el CPH2205

En la [prueba física de BURST v2](../evidence/msdc1-burst-v2-2026-12-26.json) del 26 de
diciembre de 2026 se obtuvo este resultado al entrar en EDK2.

```text
DISPLAY HANDOFF SUCCESS WRITE 1 SRC 12 TO 10 STABLE 1
GOP CTRL 000021FF PITCH 21FF1100
```

El control de la capa principal era `0x21ff`. La foto del resultado muestra
la imagen principal activa y las filas `RUN L` y `CTRL` completas, sin el
aviso amarillo superpuesto. En el arranque anterior esas filas quedaron
parcialmente ocultas. La selección de capas la hace EDK2 después de LK.
El aviso de LK antes de la entrega y el estado de desbloqueo se conservan.
El resultado de BURST v2 corresponde al diagnóstico SD. La Shell se
compiló por separado. Después, el [arranque de WinPE 43](MICROSD.md#winpe-arm64-con-grain-y-dma-43)
mostró el fondo de Windows y una ventana sin el aviso amarillo encima.
El cuerpo de la ventana seguía vacío. La prueba del [panel de bloques](MICROSD.md#winpe-arm64-con-panel-de-bloques-44)
mantiene el mismo traspaso de pantalla y solo cambia la aplicación y su inicio.

#### Por qué se investiga la opacidad

En el 44 quedaron oscuros el área cliente del terminal y el panel, incluidas
las letras, las divisiones y la barra dibujadas sin fuentes. Sí aparecieron
el marco, la barra de título y el fondo azul. Es posible comprobar si se
perderían exactamente esas zonas al mezclar la imagen como si tuviera alfa.

Se leyó el framebuffer de dos invitados CPH2205 en QEMU, sin convertirlo a
RGB. Se tomaron dos muestras por arranque, al detectar el panel y al menos
ocho segundos después. Cada fila tiene 4352 bytes, de los que 4320 son
visibles. Las coordenadas comienzan en cero y excluyen el extremo superior
de cada intervalo. Las cuatro muestras dieron el mismo resultado.

| Región | X | Y | Píxeles | Colores RGB | Cuarto byte |
| --- | --- | --- | ---: | ---: | --- |
| Panel completo | [30, 1050) | [800, 2060) | 1 285 200 | 5 | Todos 0 |
| Interior de consola | [65, 980) | [85, 521) | 398 940 | 62 | Todos 0 |
| Muestra del fondo | [66, 1010) | [2210, 2320) | 103 840 | 1 | Todos 255 |

El [formato GOP de UEFI](https://uefi.org/specs/UEFI/2.10/12_Protocols_Console_Support.html#efi-graphics-output-protocol)
reserva el cuarto byte. [Microsoft describe cómo GDI puede dejar ese byte a cero](https://devblogs.microsoft.com/oldnewthing/20210915-00/?p=105687).
La foto del CPH2205 muestra `L_CON=0x21ff` y `L_PITCH=0x21ff1100`.
En los [campos de control del MT6779](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/0e1e01b9fb281b02d1f50f12ea475d881f3fafd5/drivers/misc/mediatek/video/mt6779/dispsys/ddp_reg_ovl.h#L119-L125)
está habilitado `AEN`, con alfa constante 255. El
[bit 28 de L_PITCH](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/0e1e01b9fb281b02d1f50f12ea475d881f3fafd5/drivers/misc/mediatek/video/mt6779/dispsys/ddp_reg_ovl.h#L149-L158)
está a cero. El [controlador DRM de MediaTek](https://github.com/torvalds/linux/blob/24f91aae050e10d3744a75bb3c93d357dd54f44e/drivers/gpu/drm/mediatek/mtk_disp_ovl.c)
identifica la mezcla constante como la forma de ignorar el alfa del píxel.
Con una mezcla por píxel sobre negro se perderían los cinco colores del
panel y el contenido de la consola. El fondo azul se conservaría.

Los píxeles se midieron en los invitados. En el teléfono solo se observaron
los registros anteriores al cargador y la imagen visible. Una comparación
en el CPH2205 con el mismo WIM y un único cambio en la mezcla permitiría
contrastar esta explicación.

Para repetir el recuento, usar QEMU con la placa CPH2205, entrada directa
en EL1, `virtualization=on`, `has_el2=off` y la imagen privada del 44.
Una vez visible la ventana, guardar con `pmemsave` los 10 444 800 bytes
desde la base del framebuffer GOP en un archivo privado. Repetir tras al
menos ocho segundos y ejecutar el análisis local.

```bash
python3 scripts/winpe/check_pixels.py initial.gop panel.gop
```

### Reproducción de la prueba en PC

```console
EDK2_HEADERS=/ruta/a/edk2 bash scripts/test_display_probe.sh
```

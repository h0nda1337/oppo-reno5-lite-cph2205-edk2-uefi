# microSD nativa: lectura física y arranque EFI experimental

El lector propio de MSDC1 ya abrió aplicaciones EFI desde la microSD en el OPPO.
Con [BURST y DMA a 48 MHz](#burst-con-recepción-dma-a-48-mhz) alcanzó el
99,90 % de la velocidad sostenida de ColorOS y superó la referencia en el
prefijo y en 4 KiB aleatorios. Tras [WinPE en el OPPO](#winpe-arm64-con-mezcla-constante-45),
el [intento 46](WINDOWS11.md#resultado-en-el-cph2205) cargó el gestor de Windows 11
desde archivos independientes en la misma tarjeta. Windows se detuvo con
`INACCESSIBLE BOOT DEVICE`. El [47](WINDOWS11-PORT.md#resultado-en-el-cph2205)
llegó a «Un momento…» en el teléfono y a la pantalla de país en una
prueba del modelo del CPH2205.

Con el [48](WINDOWS11-TOUCH.md#resultado-en-el-cph2205)
el propietario vio la espera y después `CRITICAL_PROCESS_DIED`.
El 48 usó la base del 46 y conservó los archivos del 47.

[Secuencia, modos y plan de benchmarks](ROADMAP.md#fase-2-optimización-de-msdc1)

El plan de optimización parte de las implementaciones de PIO, `ReadBlocks` y el perfil de pads revisado.
[OppoMsdcLib](../OppoReno5LitePkg/Library/OppoMsdcLib/OppoMsdcLib.c) · [OppoSdDxe](../OppoReno5LitePkg/Drivers/OppoSdDxe/OppoSdDxe.c) · [Perfil de pads](../evidence/native-sd-pad-profile.json)

## Referencia de ColorOS F.72

El 26 de diciembre de 2026 medimos en el CPH2205 la microSD de pruebas con
`sources/boot.wim` de 333 251 549 bytes. El objetivo de UEFI es igualar **la
lectura directa del mismo archivo** y su latencia con una petición en curso
(QD1). Los [resultados por pasada](../evidence/msdc1-coloros-f72-2026-12-26.json)
incluyen el SHA-256 del archivo, idéntico en dos comprobaciones, y FNV-1a de
los bytes de cada carga. No se escribió en la tarjeta ni se reinició el OPPO.

| Patrón y ventana | Petición | MiB/s de lectura | MiB/s con FNV | p50 (ms) | p95 (ms) | p99 (ms) | Máximo (ms) |
|---|---:|---:|---:|---:|---:|---:|---:|
| Secuencial, primeros 16 MiB | 64 KiB | 19,058 | 16,796 | 3,286 | 3,360 | 3,485 | 117,594 |
| Aleatorio, de 80 a 208 MiB | 4 KiB | 5,886 | 5,717 | 0,673 | 0,769 | 0,809 | 1,282 |
| Secuencial, de 208 a 272 MiB | 1 MiB | 21,401 | 18,039 | 46,758 | 46,904 | 46,967 | 51,101 |
| Sostenido, primeros 256 MiB | 1 MiB | 21,369 | 18,046 | 46,792 | 46,966 | 47,170 | 162,249 |

La mediana de las cinco tasas aleatorias equivale a **1 507 lecturas/s**
sin contar el cálculo de la huella. En la prueba sostenida se leyeron
22,41 MB/s decimales. Cada tasa divide los bytes entre la suma de los
tiempos de `pread` o entre el tiempo del bucle con huella. Los percentiles
usan el rango más cercano superior entre todas las peticiones de las cinco
pasadas. El primer acceso está incluido. Los dos máximos de más de 100 ms
se conservan para comparar también el arranque de una lectura.

### Método y controles

El [lector ARM64](../scripts/sd_coloros_read.c) se ejecutó como usuario shell
en ColorOS, con un archivo normal abierto para lectura. El reloj monotónico
del teléfono mide cada petición. La salida por USB se produce una vez
cerrado el archivo. El lector temporal en almacenamiento interno se verificó
por SHA-256 y se retiró al terminar. No hubo acceso root, cambios de energía
ni borrado global de cachés. El reloj, el modo de bus de Android y las
cachés internas de la tarjeta no son observables con esta medición.

- Las 20 pasadas principales usaron `O_DIRECT`. En todas, el incremento de
  [`read_bytes` del proceso](https://man7.org/linux/man-pages/man5/proc_pid_io.5.html)
  coincidió exactamente con los bytes solicitados. La ruta pública de
  [Android usa FUSE](https://source.android.com/docs/core/storage/fuse-passthrough).
  Esa coincidencia permite distinguir los aciertos de caché del sistema
  observados aquí, sin inferir actividad eléctrica por cada petición.
- En primera lectura normal de 64 MiB, el bucle con huella alcanzó 20,73
  MiB/s con peticiones de 64 KiB y 21,73 MiB/s con peticiones de 1 MiB.
  Al sumar solo los tiempos de lectura se obtienen 24,95 y 26,83 MiB/s.
  Puede haber lectura anticipada durante el cálculo de la huella. La
  repetición de ambas cargas registró cero bytes nuevos de almacenamiento.
- `mincore` siempre indicó residencia completa. En otra pasada de 256 MiB,
  [`POSIX_FADV_DONTNEED`](https://man7.org/linux/man-pages/man2/posix_fadvise.2.html)
  dejó un resultado mixto de 131 993 600 bytes de E/S sobre 268 435 456.
  Se excluyen sus 50,37 MiB/s aparentes. Un barrido directo adicional sobre
  el mismo prefijo de 16 MiB pasó de 7,31 MiB/s con peticiones de 4 KiB a
  20,20 MiB/s con 128 KiB y 21,44 MiB/s con 1 MiB.

Para reproducir el patrón, compilar en Linux y ejecutar las cuatro órdenes
de lectura en el dispositivo con el archivo de prueba en `"$WIM"`.
Los parámetros numéricos son desplazamiento, extensión y petición en KiB
y número de peticiones. Se alternaron las tres primeras cargas cinco veces
y luego se hicieron cinco pasadas largas. El patrón aleatorio reparte 512
peticiones de 4 KiB entre 512 franjas de 256 KiB. Usa xorshift32 con semilla
`0x22056779`, elige una posición por franja y permuta su orden.

```sh
aarch64-linux-gnu-gcc -O2 -Wall -Wextra -Werror -static -s scripts/sd_coloros_read.c -o sd-read
```

```sh
./sd-read "$WIM" 0 16384 64 256 seq direct
./sd-read "$WIM" 81920 131072 4 512 rand direct
./sd-read "$WIM" 212992 65536 1024 64 seq direct
./sd-read "$WIM" 0 262144 1024 256 seq direct
```

Guardar cada salida JSON por separado en el anfitrión y pasar las cinco de
una misma carga a [`sd_read_reference.py`](../scripts/sd_read_reference.py).
El análisis rechaza diferencias de huella, geometría, cómputo de bytes
directos o duración. Las pruebas del anfitrión usan archivos sintéticos.

El intento 24 midió 1 141 KiB/s con FNV sobre un WIM de otro tamaño.
STREAM repite el control CMD17 sobre el mismo archivo que ColorOS.

A 13 MHz y cuatro bits, el máximo aritmético antes de comandos y CRC es
6,50 MB/s (6,20 MiB/s). Agrupar sectores puede reducir esperas dentro de
ese límite. Igualar ColorOS en secuencial exige además un modo más rápido
validado en la placa. Las [velocidades de bus SD](https://www.sdcard.org/developers/sd-standard-overview/bus-speed-default-speed-high-speed-uhs-sd-express/)
son límites de señalización, distintos de las medidas de archivo.

## STREAM en el OPPO a 13 MHz

El 26 de diciembre de 2026 el mismo `boot.wim` de ColorOS pasó por el lector
UEFI dos veces en un arranque. Primero medimos un sector por CMD17. Después
usamos hasta 128 sectores por CMD18 y cambiamos la espera del FIFO. En ambos
casos el bus trabajó en SDR a cuatro bits, con la misma política de FAT32.
[Medición física y huellas](../evidence/msdc1-stream-13mhz-2026-12-26.json)

| Prueba | KiB/s | KiB/s con FNV | p50 (ms) | p95 (ms) | p99 (ms) | Máximo (ms) | Sectores leídos |
|---|---:|---:|---:|---:|---:|---:|---:|
| S17 · 256 × 64 KiB | 1 315 | 1 302 | 48,786 | 49,331 | 49,415 | 72,227 | 32 832 |
| R17 · 512 × 4 KiB | 1 102 | 1 093 | 3,619 | 3,986 | 4,093 | 31,685 | 4 160 |
| S18 · 256 × 64 KiB | 6 018 | 5 746 | 10,630 | 10,647 | 10,648 | 10,707 | 32 768 |
| R18 · 512 × 4 KiB | 2 694 | 2 638 | 1,521 | 1,881 | 1,975 | 2,058 | 4 096 |

**Qué cambió.** La lectura secuencial pasó de 1,28 a **5,88 MiB/s** (4,58×).
El tiempo mediano de una petición aleatoria de 4 KiB se redujo un 58 %.
La tasa secuencial alcanzó el 94,8 % de los 6,50 MB/s teóricos del bus.
Frente a ColorOS faltan 13 497 KiB/s en secuencial y reducir la latencia
p95 aleatoria en 1,112 ms. Para avanzar hay que estudiar un reloj mayor.
El intento 24 queda como antecedente con un WIM distinto.

**Cómo leer las cifras.** El [diagnóstico](../OppoReno5LitePkg/Drivers/OppoBdsDxe/SdStream.c)
usa una petición a la vez, mide `Read` y, en aleatorio, incluye `SetPosition`.
Divide los KiB entre la suma de esos tiempos. La segunda tasa incluye el
bucle y el FNV. El contador de tiempo va a 13 MHz. Las tasas se truncan y
los percentiles por rango se redondean al microsegundo. Las dos lecturas
secuenciales devolvieron `FB3F35532042AE22` y las aleatorias `101D07782E02B96D`,
idénticas a las del lector Android. Cada control CMD17 leyó 64 sectores más
de los solicitados. La segunda pasada pudo aprovechar los metadatos en
caché. Las cifras incluyen el efecto conjunto de agrupar comandos y atender
el FIFO con menos esperas. Son una pasada por perfil frente a cinco en
ColorOS. La prueba de 256 MiB en UEFI sigue pendiente.

**Integridad y vuelta al perfil inicial.** El controlador cotejó cuatro
sectores con CMD17 y CMD18, y luego completó 768 peticiones de archivo.
Registró 769 CMD18, 769 CMD12 y 769 comprobaciones de estado CMD13, sin fallo.
Comprueba la liberación de DAT0 y el estado TRAN con READY_FOR_DATA.
La variante vuelve a inicializar la tarjeta y valida el perfil de 13 MHz.
La foto mostró `STAGE 5 BACK SUCCESS` y `SD STREAM END`. El diagnóstico pide
un reinicio a los 90 segundos. Fastboot confirmó la escritura posterior del
recovery original y ColorOS F.72 completó el arranque. Los SHA-256 del WIM y
de `BOOTAA64.EFI` se mantuvieron. La tarjeta solo se leyó.

### Comparación de caché y reproducción en PC

La [configuración de EDK2](https://github.com/tianocore/edk2/blob/b03a21a63e3bd001f52c527e5a57feddb53a690b/FatPkg/EnhancedFatDxe/DiskCache.c#L650-L693)
usa [páginas de datos de 64 KiB](https://github.com/tianocore/edk2/blob/b03a21a63e3bd001f52c527e5a57feddb53a690b/FatPkg/EnhancedFatDxe/Fat.h#L78-L82)
para FAT32. Una lectura parcial puede traer la página completa. La
[copia de compilación](../scripts/stage_sd_fat.py) reduce el tamaño al menor
entre un clúster y 4 KiB en FAT32 de solo lectura con sectores de 512 bytes.
La caché de metadatos conserva sus parámetros. La fuente de EDK2 se mantiene
intacta. El modo 1 usa el componente original. El modo 2 incluye el ajuste.

En QEMU, una tarjeta sintética de 384 MiB con clústeres de 2 KiB entregó
los mismos bytes con ambas políticas. Para 512 peticiones aleatorias de
4 KiB, el recuento CMD18 bajó de 65 536 a 4 096 sectores (32 a 2 MiB).
Con CMD17 bajó de 66 240 a 4 800 sectores. Es una comparación de tráfico.
Solo el modo 2 se midió en el teléfono.

Con las dependencias de compilación nativa y del modelo QEMU, `patch`,
`dosfstools` y `mtools`, usar un directorio de compilación nuevo para el
modelo. Cada arranque solo contiene datos sintéticos y una cabecera PE de
prueba sin código ejecutable.

```bash
python3 scripts/build_ram_machine.py "$ARCHIVO_QEMU" "$MODELO" --stream
for mode in 1 2; do
  NATIVE_SD_POWER_LAB=1 NATIVE_SD_FAST_READ_LAB=1 NATIVE_SD_STREAM_LAB=$mode \
    bash scripts/build_native_firmware.sh
  lab=sd-stream-lab
  if [ "$mode" = 2 ]; then lab=sd-stream-fat-lab; fi
  python3 scripts/run_sd_stream.py "$MODELO/build/qemu-system-aarch64" \
    ".build/native/$lab/OPPONATIVE.fd"
done
```

El [modelo](../scripts/run_sd_stream.py) comprueba datos, comandos,
límites y reinicio en el caso válido y ante CRC de datos, CRC de parada,
contenido discordante y tarjeta de un bit. Las pruebas de PC también
cubren errores tardíos del FIFO, esperas acotadas y muestras incompletas.
Los modos STREAM quedan separados de las variantes de arranque de sistemas
operativos.

## RATE en el OPPO a 22,75 MHz

El 26 de diciembre de 2026 el OPPO leyó el prefijo de 16 MiB a
**10,11 MiB/s** y respondió a la mitad de las lecturas aleatorias
de 4 KiB en **1,238 ms** o menos. En el mismo arranque se midió primero
el perfil de 13 MHz con CMD18. La tasa secuencial creció un 72,5 % y
el p50 aleatorio se redujo un 18,7 %. El máximo aritmético del bus de
cuatro bits a 22,75 MHz es 11,375 MB/s. Se alcanzó el 93,2 % de ese límite.
[Medición, relojes y huellas](../evidence/msdc1-rate-2026-12-26.json)

| Petición y frecuencia | KiB/s | KiB/s con FNV | p50 (ms) | p95 (ms) | p99 (ms) | Máximo (ms) | Sectores |
|---|---:|---:|---:|---:|---:|---:|---:|
| 64 KiB a 13 MHz | 6 005 | 5 735 | 10,631 | 10,648 | 10,650 | 16,280 | 32 832 |
| 4 KiB a 13 MHz | 2 672 | 2 617 | 1,522 | 1,885 | 1,985 | 7,074 | 4 160 |
| 64 KiB a 22,75 MHz | 10 356 | 9 578 | 6,175 | 6,192 | 6,193 | 6,371 | 32 768 |
| 4 KiB a 22,75 MHz | 3 335 | 3 249 | 1,238 | 1,601 | ≈1,688 | 1,775 | 4 096 |

El último dígito del p99 de 4 KiB a 22,75 MHz tiene poco contraste en
la foto. Los dos patrones coincidieron con las huellas de ColorOS. Hubo
1 542 CMD18, 1 542 paradas y 1 542 comprobaciones, sin error comunicado.
La primera pareja leyó 64 sectores más en cada carga. La caché de
metadatos puede favorecer a la segunda. Es una pasada por perfil. En
comparación con la mediana de cinco pasadas de ColorOS, se obtuvo
un 53,1 % de la tasa secuencial y un 55,3 % de la aleatoria.

La placa devolvió `031D89D8` para el registro de tasa de MSDCPLL, unos
384 MHz. El modo 3 exige 400 MHz para usar esa fuente. En su lugar
verificó MAINPLL a 1 092 MHz, seleccionó la entrada 2 de 182 MHz y
dividió entre ocho. CMD6 indicó `MODES 03 SEL 0 VER 0`. La tarjeta
anunció High Speed y permaneció en Default Speed. Se verificó el
regreso al perfil inicial. Fastboot confirmó la escritura del recovery
F.72 y se comprobó el arranque de ColorOS. Los SHA-256 de `boot.wim`
y `BOOTAA64.EFI` permanecieron iguales.

### Cómo se elige el reloj

El modo 3 inicia la misma ruta de cuatro bits a 13 MHz y mide ambas
cargas con CMD18. Comprueba el perfil del árbol de la placa, incluido
`clk_src` 4, la capacidad SD High Speed y la región de APMIXED. El CSD
debe permitir al menos 25 MHz. Si el CSD anuncia la clase 10 y el SCR
permite la consulta, CMD6 en modo 0 devuelve el estado de 64 bytes.
El argumento `0x00fffff0` consulta la función predeterminada del grupo 1.
La selección de ancho con ACMD6 es independiente de esta consulta.

El [selector de MSDC1](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/0e1e01b9fb281b02d1f50f12ea475d881f3fafd5/drivers/clk/mediatek/clk-mt6779.c#L642-L648)
del MT6779 admite `msdcpll_d2` y `mainpll_d3_d2` en las posiciones 4 y 2.
El [controlador del reloj](../OppoReno5LitePkg/Library/OppoMsdcLib/SdClock.c)
lee dos veces los registros de la fuente elegida y exige alimentación,
habilitación, estabilidad de las lecturas y el valor nominal calculado
desde 26 MHz. Tiene prioridad la entrada de 200 MHz. La alternativa es
182 MHz. Se consultaron el [mapa de PLL](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/0e1e01b9fb281b02d1f50f12ea475d881f3fafd5/drivers/clk/mediatek/clk-mt6779.c#L1721-L1747),
el [cálculo de tasa](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/0e1e01b9fb281b02d1f50f12ea475d881f3fafd5/drivers/clk/mediatek/clk-pll.c#L113-L140),
el [selector y su actualización](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/0e1e01b9fb281b02d1f50f12ea475d881f3fafd5/drivers/clk/mediatek/clk-mt6779.c#L1022-L1027)
y la [interpretación de CMD6](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/0e1e01b9fb281b02d1f50f12ea475d881f3fafd5/drivers/mmc/core/sd.c#L312-L385)
del kernel publicado por OPPO. La implementación de placa es propia.

Con DAT0 libre, el bus inactivo y el FIFO vacío, se programa primero
el divisor entre ocho. El reloj de la tarjeta baja momentáneamente a
3,25 MHz. Solo después se cambia la fuente de MSDC1. Los valores de
25 o 22,75 MHz se deducen de la configuración y del divisor. El campo
`HZ` de la primera fila identifica el contador de tiempo. La fila
`MUX` da el reloj SD en Hz y las etiquetas de medición usan kHz.
Se comparan cuatro sectores antes y después de cambiar el selector.
Al terminar, se comprueba el regreso a la fuente de 26 MHz antes de
reiniciar la tarjeta. Un fallo de retorno impide enviar más comandos.
No se programa ningún PLL, no se cambia a 1,8 V y RATE no activa High Speed.

El [modelo de prueba](../scripts/qemu-hardware/native-ram/sd-rate.patch)
vigila comandos, divisor y escrituras de reloj. En QEMU comprobamos ambas
fuentes, dos PLL inactivos, una respuesta CMD6 incoherente, un dato
alterado al acelerar, un selector que ignora la restauración y una tarjeta
de un bit. Cada caso termina con reinicio del invitado. Las dos rutas
correctas completan 1 552 lotes, incluidos el control de integridad y los
accesos a metadatos del FAT32 sintético. La simulación permite comprobar
el orden y los datos. No mide latencia ni integridad de señal de la placa.

```sh
python3 scripts/build_ram_machine.py "$ARCHIVO_QEMU" "$MODELO_RATE" --rate
NATIVE_SD_POWER_LAB=1 NATIVE_SD_FAST_READ_LAB=1 NATIVE_SD_STREAM_LAB=3 \
  bash scripts/build_native_firmware.sh
python3 scripts/run_sd_stream.py "$MODELO_RATE/build/qemu-system-aarch64" \
  .build/native/sd-rate-lab/OPPONATIVE.fd --jobs 2
```

## PACE en el OPPO a 48 MHz

El 26 de diciembre el CPH2205 completó las seis mediciones de PACE.
La tarjeta aceptó High Speed y la lectura alcanzó **15,635 MiB/s** en
los primeros 16 MiB. En las 512 lecturas de 4 KiB, la mediana bajó
a **0,789 ms** y el 95 % terminó en 0,876 ms o menos.
El [registro físico de PACE](../evidence/msdc1-pace-2026-12-26.json)
recoge un arranque y una pasada por combinación de reloj y carga.

| Reloj nominal | Petición | KiB/s | KiB/s con FNV | p50 (µs) | p95 (µs) | p99 (µs) | Máximo (µs) |
|---|---|---:|---:|---:|---:|---:|---:|
| 13 MHz | 64 KiB secuencial | 6 005 | 5 734 | 10 631 | 10 648 | 10 650 | 16 280 |
| 13 MHz | 4 KiB aleatorio | 3 354 | 3 268 | 1 194 | 1 291 | 1 311 | 7 106 |
| 24 MHz | 64 KiB secuencial | 10 922 | 10 060 | 5 855 | 5 872 | 5 873 | 5 932 |
| 24 MHz | 4 KiB aleatorio | 4 726 | 4 557 | 829 | 1 007 | 1 026 | 1 222 |
| 48 MHz | 64 KiB secuencial | 16 010 | 14 223 | 3 993 | 4 010 | 4 011 | 4 079 |
| 48 MHz | 4 KiB aleatorio | 5 148 | 4 948 | 789 | 876 | 896 | 1 090 |

Con el mismo archivo y las mismas posiciones, a 48 MHz se alcanzó el
**82,0 %** del caudal secuencial corto de ColorOS y el **85,4 %** del
aleatorio. Faltan unos 116 µs en p50 y 107 µs en p95 para igualar los
tiempos de referencia de 4 KiB. El cálculo usa las medidas de ColorOS en
nanosegundos. La comparación pendiente es de cinco pasadas por carga,
incluidas las ventanas de 64 y 256 MiB con peticiones de 1 MiB.

A 13 MHz, la mediana de 4 KiB pasó de 1 522 µs en RATE a 1 194 µs en
PACE. A cada frecuencia se midieron 6 µs por petición secuencial y 12 µs
por petición aleatoria fuera del lector. Duplicar el reloj de 24 a 48 MHz
aumentó el caudal secuencial un 46,6 % y redujo la mediana aleatoria
40 µs. La siguiente prueba debe separar el coste de extraer datos del
FIFO del tiempo de espera de la tarjeta y del coste de los comandos.

Las seis huellas FNV-1a coincidieron con las de ColorOS. El primer par
incluyó 64 sectores adicionales por carga. Las demás filas leyeron
exactamente los sectores de datos esperados. Las 2 312 operaciones CMD18
tuvieron su parada y su consulta de estado. El controlador terminó sin
fallos y verificó el retorno a 13 MHz. El teléfono se reinició por
temporizador. Fastboot confirmó la escritura del recovery de fábrica
F.72 y se verificó el arranque de ColorOS. Los SHA-256 de `BOOTAA64.EFI`
y `boot.wim` seguían intactos. El diagnóstico de solo lectura no arrancó
otro sistema ni cambió el perfil de arranque habitual.

### Coste de buscar una posición en FAT32

`FatOFilePosition` recorre la cadena de clústeres al avanzar y puede
volver a la cabecera al retroceder. Una consulta a la tabla FAT puede
resolverse en caché y aun así consumir tiempo de CPU. Para separar ese
coste de la transferencia de datos, medimos el número de consultas en
la función original de EDK2 y en una copia con un [índice de
posiciones](../scripts/sd_seek.h). La [prueba en PC](../scripts/test_sd_seek.c)
usa las mismas 512 posiciones aleatorias y un archivo de 333 251 549 bytes.
Verifica dirección de disco, clúster y longitud en cadenas contiguas
y fragmentadas, con tamaños de clúster de 2 a 64 KiB.

| Clúster | Cadena | Consultas originales | Con índice |
|---|---|---:|---:|
| 2 KiB | contigua | 21 888 110 | 366 548 |
| 2 KiB | fragmentada | 21 888 370 | 367 055 |
| 4 KiB | ambas | 10 944 055 | 183 274 |
| 32 KiB | ambas | 1 368 334 | 23 125 |
| 64 KiB | ambas | 684 355 | 11 691 |

Cada archivo abierto reserva 1 040 bytes para 256 entradas y cuatro
campos de control. Solo se registran clústeres ya alcanzados por el
recorrido habitual. El índice se limita a archivos en un FAT32 de solo
lectura con sectores de 512 bytes. Se descarta al cerrar el archivo o
al perder las condiciones de uso. Las cifras de esta tabla cuentan accesos
a la FAT, incluidos aciertos de caché. No equivalen a comandos SD ni a
una multiplicación de la velocidad del dispositivo.

### Cómo prueba PACE el modo High Speed

PACE usa el mismo lector multibloque para las tres parejas de lecturas.
La [selección del reloj](../OppoReno5LitePkg/Library/OppoMsdcLib/SdClock.c)
acepta además la combinación de control, frecuencia y alimentación de
MSDCPLL que vimos en RATE. En el [árbol de reloj de MT6779](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/0e1e01b9fb281b02d1f50f12ea475d881f3fafd5/drivers/clk/mediatek/clk-mt6779.c#L340-L346),
la entrada [4 de MSDC1](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/0e1e01b9fb281b02d1f50f12ea475d881f3fafd5/drivers/clk/mediatek/clk-mt6779.c#L642-L648)
divide ese reloj entre dos. De los 384 MHz nominales se obtienen 192 MHz.
Con esa entrada, el divisor inicial entre ocho da 24 MHz y el divisor entre
cuatro da 48 MHz. El diagnóstico conserva las alternativas de 200 MHz
(25 y 50 MHz) y 182 MHz (22,75 y 45,5 MHz). No reprograma los PLL.

El [controlador](../OppoReno5LitePkg/Library/OppoMsdcLib/OppoMsdcLib.c)
comprueba la clase de comandos, el SCR y la respuesta de 64 bytes de CMD6
en modo de consulta. Tras el segundo par de mediciones, si la tarjeta
anuncia High Speed y el bus está libre, solicita la función 1 del grupo 1
con una selección volátil. El parámetro y la confirmación de la función
siguen la [codificación de CMD6](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/0e1e01b9fb281b02d1f50f12ea475d881f3fafd5/drivers/mmc/core/sd_ops.c#L274-L305)
y la [lectura del estado](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/0e1e01b9fb281b02d1f50f12ea475d881f3fafd5/drivers/mmc/core/sd.c#L312-L385)
del kernel publicado por OPPO. Se conserva el voltaje de la prueba
anterior. Se excluyen UHS-I, CMD11, DMA y las escrituras en la tarjeta.

Se comprueban de nuevo el selector, el PLL y el divisor. Cada subida
requiere comparar byte a byte cuatro sectores antes y después. Solo tras
aceptar High Speed se usa el segundo divisor y se permite superar la tasa
de transferencia del CSD en modo predeterminado. Se mantiene el límite
del [bus High Speed](https://www.sdcard.org/developers/sd-standard-overview/bus-speed-default-speed-high-speed-uhs-sd-express/)
de 25 MB/s decimales a 50 MHz y cuatro bits. En las dos frecuencias
aceleradas se reduce a 1 µs la espera entre consultas de respuesta y
cuando el FIFO está vacío. Un fallo corta la medición. Antes de enviar
comandos de reinicialización se comprueba la vuelta al reloj de origen.

`FILE US` indica en cada fila el promedio de microsegundos por petición
que transcurren fuera de `OppoMsdcRead`. Se resta la suma de los tiempos
del lector de bloques del tiempo de posicionamiento y lectura. Incluye el
trabajo en FAT32, las capas de EDK2 y la instrumentación. Excluye apertura,
cierre y huella. Comparar la fila de 13 MHz con RATE ayuda a estimar el
efecto del índice, aunque son arranques distintos y PACE añade contadores.
La tasa sin huella es la referencia para comparar con ColorOS.

### Reproducción de PACE en PC

El [modelo PACE](../scripts/qemu-hardware/native-ram/sd-pace.patch) se
aplica sobre una copia exacta del modelo RATE. Las comprobaciones de host
usan las cabeceras de la dependencia EDK2 fijada. El modelo simula los
registros de RATE, las otras dos frecuencias, el rechazo de High Speed,
la falta de soporte, errores de CRC y de datos, el fallo de restauración
del selector, la ausencia de PLL válidos, una respuesta incoherente
y una tarjeta limitada a un bit. Los tiempos del emulador no sirven
como medidas del teléfono.

```sh
export EDK2_HEADERS="$EDK2_SOURCE"
bash scripts/test_sd_seek.sh
bash scripts/test_msdc.sh
bash scripts/test_sd_benchmark.sh
python3 scripts/build_ram_machine.py "$ARCHIVO_QEMU" "$MODELO_PACE" --pace
NATIVE_SD_POWER_LAB=1 NATIVE_SD_FAST_READ_LAB=1 NATIVE_SD_STREAM_LAB=4 \
  bash scripts/build_native_firmware.sh
python3 scripts/run_sd_stream.py "$MODELO_PACE/build/qemu-system-aarch64" \
  .build/native/sd-pace-lab/OPPONATIVE.fd --jobs 2
```

## BURST en el OPPO a 48 MHz

En el CPH2205, el lector de UEFI ya supera la referencia de ColorOS
en las **lecturas aleatorias de 4 KiB** de esta tarjeta. Las cinco
pasadas dieron entre 6,386 y 6,388 MiB/s, con unas 1 635 lecturas/s
en la mediana. En las 2 560 peticiones, la mediana de latencia bajó
50,461 µs y el p95 bajó 37,307 µs respecto a ColorOS.

[Datos de BURST y controles](../evidence/msdc1-burst-2026-12-26.json) · [Referencia de ColorOS](#referencia-de-coloros-f72)

| Carga | UEFI (MiB/s) | ColorOS (MiB/s) | Tasa relativa | p50 UEFI (ms) | p95 (ms) | p99 (ms) | Máximo (ms) |
|---|---:|---:|---:|---:|---:|---:|---:|
| S · Prefijo | 18,213 | 19,058 | 95,6 % | 3,430 | 3,464 | 3,468 | 3,685 |
| R · Aleatorio | 6,388 | 5,886 | 108,5 % | 0,622 | 0,731 | 0,780 | 1,059 |
| W · Ventana | 19,330 | 21,401 | 90,3 % | 51,693 | 51,888 | 52,542 | 52,754 |
| L · Sostenido | 19,337 | 21,369 | 90,5 % | 51,691 | 51,888 | 51,893 | 51,957 |

Quedan **0,845 MiB/s** en el prefijo y **2,032 MiB/s** en sostenido para
igualar las medianas de ColorOS. La petición de 1 MiB en lectura sostenida
tardó 4,899 ms más en la mediana. Las medianas de velocidad con el cálculo
FNV incluido fueron 15,441, 6,010, 16,235 y 16,240 MiB/s en el mismo orden.
En cada una de las cuatro cargas coinciden los datos FNV-1a de los dos
sistemas y los sectores contados durante las mediciones corresponden a los
bytes solicitados. La comparación se limita a este archivo y esta tarjeta,
con cinco pasadas en un arranque de UEFI.

A 48 MHz, el control escalar del mismo arranque dio 15 996 KiB/s en S
y 5 195 KiB/s en R. El lector por grupos ganó un 16,6 % y un 25,9 %
respectivamente frente a ese control de una pasada. La fase aleatoria
por grupos tardó en promedio 390 µs hasta el primer dato, 201 µs en
transferir el resto, 8 µs en cerrar y 12 µs fuera del lector de bloques.
El cálculo independiente con las cinco tasas da 611,56 µs por petición.

El aviso heredado de LK tapó el inicio de la primera tasa individual de L
y parte de las dos filas de fases. Se conservan como `null` los datos que
no se leen. De esa tasa individual solo se ve el sufijo `803629`. La
mediana de L, sus percentiles y su huella se leen completos en pantalla.
Las otras tres medianas se pudieron recalcular desde las cinco tasas.

El teléfono mostró `SD BURST SUCCESS STAGE 30`, regreso correcto a 13 MHz,
9 354 CMD18, 9 354 paradas, 9 354 consultas y cero fallos de comando o
interrupción. La lectura por grupos sumó 443 023 872 palabras de cuatro
bytes, incluidas las 512 de la muestra de comprobación. Hubo 3 200 lecturas
largas y el máximo fue de 1 024 sectores. Tras el reinicio, Fastboot
confirmó la escritura del recovery F.72 original. Se comprobó por ADB el
arranque completo de ColorOS, con batería al 100 % y las mismas huellas
SHA-256 de `sources/boot.wim` y `EFI/BOOT/BOOTAA64.EFI`. La confirmación
de Fastboot no incluye una relectura de la partición.

### Cómo compara BURST el lector con ColorOS

El perfil BURST repite las seis mediciones de PACE y conserva sus datos como
control del mismo arranque. Solo después de negociar y comprobar High Speed
vuelve a leer cuatro sectores al mismo reloj y compara las dos rutas de PIO.
No introduce otro cambio de voltaje, frecuencia ni tamaño de página.
La microSD se mantiene en solo lectura.

El [lector por grupos](../OppoReno5LitePkg/Drivers/OppoSdDxe/SdFifo.h) usa el
mismo registro RXDATA de MSDC1. La región `0x11240000` ya está mapeada
como memoria de dispositivo en [SEC](../OppoReno5LitePkg/Sec/NativeMain.c).
El controlador comprueba los indicadores de error, el espacio de destino y
la ocupación del FIFO antes de pedir hasta 32 palabras completas. Con un destino
alineado, el binario AArch64 usa ocho lecturas de 32 bits de la misma dirección
y cuatro escrituras de pares en RAM por grupo de ocho. Se mantienen la ruta
por bytes para destinos sin alinear, los tamaños residuales, la comprobación
del último CRC, la parada explícita y la consulta de estado. La prueba no usa
DMA ni comandos de escritura en la tarjeta.

Para una petición de 1 MiB, el [controlador](../OppoReno5LitePkg/Library/OppoMsdcLib/OppoMsdcLib.c)
limita cada CMD18 a 1 024 sectores, es decir, 512 KiB. El límite sigue la
[configuración de MT6779](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/0e1e01b9fb281b02d1f50f12ea475d881f3fafd5/drivers/mmc/host/mediatek/ComboA/mt6779/msdc_cust.h#L476-L481)
y la [publicación del máximo por el host](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/0e1e01b9fb281b02d1f50f12ea475d881f3fafd5/drivers/mmc/host/mediatek/ComboA/sd.c#L5032-L5033)
en las fuentes de OPPO. El resto de los perfiles conserva el límite de 128.
En la lectura larga se suma al máximo de sondeos una iteración por palabra.
Esto admite vaciados parciales de una sola palabra y acota la espera
si deja de haber datos.

El [banco de pruebas](../OppoReno5LitePkg/Drivers/OppoBdsDxe/SdBurst.h) abre
el archivo para cada pasada y mide una petición cada vez. Alterna cinco veces
el prefijo de 16 MiB (S), las 512 posiciones de 4 KiB (R) y la ventana de
64 MiB desde 208 MiB (W). Termina con cinco lecturas de los primeros 256 MiB
(L). En total son 1 690 MiB de datos medidos en 5 440 peticiones, además
del control y las comprobaciones. El lector incluye el primer acceso y no
borra las cachés internas de la tarjeta. Los bloques del archivo pueden
estar acompañados de lecturas de metadatos. Los contadores de sectores
permiten distinguir ambos costes.

La consola imprime las cinco tasas y la mediana en milésimas de KiB/s.
Mide también la mediana con huella incluida. Para p50, p95, p99 y el máximo
ordena las duraciones de las cinco pasadas juntas y convierte el valor del
rango correspondiente a nanosegundos. El contador de 13 MHz tiene una
resolución de unos 77 ns. El redondeo a nanosegundos facilita la comparación
con la referencia de ColorOS. Las huellas se calculan con los bytes leídos,
fuera del intervalo de cada petición. Las pasadas de una carga deben coincidir
entre sí. S y R se comprueban también contra el control. Después se contrastan
las cuatro huellas con una referencia independiente.

`FIRST`, `DATA`, `STOP` y `FILE` son promedios en µs por petición. El primero
incluye preparar el controlador, enviar el comando y esperar hasta que se
detecta la primera palabra. El segundo cubre la entrega de datos y el fin de
transferencia. El tercero incluye el cierre y la comprobación de estado.
El último recoge el tiempo fuera del lector de bloques. Puede quedar una
pequeña diferencia por la gestión interna entre transferencias y el redondeo.
Los dos caminos se instrumentan por igual a la misma frecuencia.

El diagnóstico deja de empezar nuevas peticiones de medición una vez agotado
su presupuesto de 165 s. Solicita el reinicio a los 210 s desde la entrada
en BDS. Un bloqueo del sistema puede impedir el retorno por temporizador.

### Reproducción de BURST en PC

El [modelo en QEMU](../scripts/qemu-hardware/native-ram/sd-burst.patch)
amplía una copia verificada de PACE. Registra por separado el número de bloques
de cada CMD18 y los cierres. En los casos completos con datos sintéticos vio
3 200 transferencias largas de 1 024 bloques cada una y 9 396 comandos
multibloque en total, cada uno con su parada y consulta de estado.
El [verificador](../scripts/run_sd_stream.py) exige contadores independientes,
las huellas de los datos de prueba y el reinicio. Se probaron 16 casos,
incluidos cambios de datos, CRC al final de una lectura de 512 KiB,
una ocupación de FIFO inválida y un selector que no vuelve a su posición.
Los seis casos repetidos con el ejecutable de prueba dieron los mismos
contadores y huellas. Las tasas del emulador dependen de la PC.

Para reproducirlos hace falta la base de EDK2 fijada por el proyecto y
el archivo de QEMU preparado para el modelo. Se usa un directorio nuevo
para la compilación. Estos pasos funcionan sin el teléfono.

```sh
export EDK2_HEADERS="$EDK2_SOURCE"
bash scripts/test_msdc.sh
bash scripts/test_sd_benchmark.sh
bash scripts/test_sd_seek.sh
python3 scripts/build_ram_machine.py "$ARCHIVO_QEMU" "$MODELO_BURST" --burst
NATIVE_SD_POWER_LAB=1 NATIVE_SD_FAST_READ_LAB=1 NATIVE_SD_STREAM_LAB=5 \
  bash scripts/build_native_firmware.sh
python3 scripts/run_sd_stream.py "$MODELO_BURST/build/qemu-system-aarch64" \
  .build/native/sd-burst-lab/OPPONATIVE.fd --jobs 2
```

El [comparador de la placa](../scripts/compare_sd_reads.py) verifica la
identidad del archivo, los bloques leídos y las cuatro huellas. Distingue las medianas recalculadas
de la mediana que solo pudo validarse parcialmente.
Indica cuántas pasadas alcanzaron la mediana de ColorOS. Una diferencia
positiva de latencia indica una lectura más lenta en UEFI. Se comparan
los valores antes de redondearlos a milisegundos.

```sh
python3 scripts/compare_sd_reads.py evidence/msdc1-burst-2026-12-26.json
```

## BURST v2 en el OPPO a 48 MHz

**26 de diciembre de 2026.** En el [segundo arranque de BURST](../evidence/msdc1-burst-v2-2026-12-26.json)
se pudieron leer las veinte tasas individuales, incluidos los cinco
resultados de `RUN L`. La comparación usa la misma tarjeta, el mismo
`boot.wim` y las cuatro cargas de [ColorOS F.72](#referencia-de-coloros-f72).
Las tasas son medianas de cinco pasadas sin el cálculo de la huella.
Los tiempos son los percentiles conjuntos de las peticiones de EDK2.

| Carga | EDK2 MiB/s | ColorOS MiB/s | Proporción | p50 ms | p95 ms | p99 ms | Máx. ms |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| S · Prefijo | 18,338 | 19,058 | 96,2 % | 3,402 | 3,437 | 3,440 | 3,670 |
| R · Aleatorio | 6,403 | 5,886 | 108,8 % | 0,621 | 0,731 | 0,780 | 1,064 |
| W · Ventana | 19,480 | 21,401 | 91,0 % | 51,329 | 51,432 | 52,200 | 52,393 |
| L · Sostenido | 19,484 | 21,369 | 91,2 % | 51,331 | 51,432 | 51,437 | 51,438 |

Las cinco pasadas aleatorias de 4 KiB superaron la mediana de velocidad de
ColorOS. En esa carga el p50 fue 52 µs menor, el p95 fue 38 µs menor y
el p99 fue 30 µs menor. Ninguna de las quince pasadas secuenciales alcanzó
su mediana de referencia. La mejora sostenida frente a la primera versión
fue de 19,337 a 19,484 MiB/s. Es una comparación entre dos arranques con
cambios simultáneos en la recepción y en la composición de pantalla.
No permite aislar el efecto de cada cambio.

| Media por petición, µs | Hasta el primer dato | Datos | Cierre | Archivo |
| --- | ---: | ---: | ---: | ---: |
| Prefijo de 64 KiB, control | 212 | 3771 | 8 | 6 |
| Prefijo de 64 KiB, agrupado | 213 | 3181 | 8 | 6 |
| Aleatorio de 4 KiB, control | 512 | 237 | 8 | 12 |
| Aleatorio de 4 KiB, agrupado | 390 | 199 | 8 | 12 |
| Ventana de 1 MiB por petición | 714 | 50559 | 16 | 40 |
| Sostenido de 1 MiB por petición | 717 | 50567 | 16 | 23 |

En la lectura sostenida, cada petición tardó en promedio 51,324 ms.
Para alcanzar los 21,369 MiB/s de ColorOS se necesitan unos 46,797 ms
por MiB. Solo la entrega de datos tarda 50,567 ms. Incluso eliminando
el resto de las fases quedaría una brecha de 3,770 ms. Para orientar
la próxima prueba interesa medir si la FIFO obliga a pausar el reloj
durante una transferencia.

Las cuatro huellas coincidieron con ColorOS. Se contaron 9354 CMD18,
9354 paradas y 9354 comprobaciones de estado, con cero fallos registrados,
3200 lecturas de 512 KiB y cero sectores adicionales en las series.
El firmware indicó `STAGE 30`, retorno a 13 MHz y restauración del
selector. Fastboot confirmó la escritura de la copia de recovery F.72.
ADB verificó el arranque de ColorOS y las huellas originales de
`BOOTAA64.EFI` y `boot.wim`. No se releyó la partición de recovery.

### Qué mide la segunda versión

En [la ruta de recepción](../OppoReno5LitePkg/Drivers/OppoSdDxe/SdFifo.h)
cada transferencia agrupada lleva una barrera al entrar y otra al salir.
Las lecturas volátiles de estado, ocupación y datos son de 32 bits y están
en el mismo periférico MSDC1, en una región de tipo Device-nGnRnE. La
[guía de Arm](https://developer.arm.com/-/media/Arm%20Developer%20Community/PDF/Learn%20the%20Architecture/Armv8-A%20memory%20model%20guide.pdf?revision=58b1dd0a-3800-4218-b21a-f95a0332034c#page=17)
describe el orden de acceso a un mismo dispositivo. EDK2 fija el atributo
en [MAIR](https://github.com/tianocore/edk2/blob/b03a21a63e3bd001f52c527e5a57feddb53a690b/MdePkg/Include/AArch64/AArch64Mmu.h#L14)
y lo aplica en [la tabla de traducción](https://github.com/tianocore/edk2/blob/b03a21a63e3bd001f52c527e5a57feddb53a690b/UefiCpuPkg/Library/ArmMmuLib/AArch64/ArmMmuLibCore.c#L98-L99).
En el binario AArch64 se comprobaron cargas individuales desde la FIFO.
Las escrituras por pares se dirigen al búfer en RAM cuando está alineado.
La variante mantiene PIO, los controles de PACE, el límite por falta de
progreso, la comprobación de CRC al final, CMD12 y CMD13.

Las filas `W GROUP` y `L GROUP` añaden los promedios de las peticiones de
1 MiB. Para cada carga, el comparador reconstruye la duración media a
partir del recíproco de cada una de las cinco tasas. Verifica la suma
de fases con margen para el redondeo de los cuatro tiempos. Los valores
de `CTRL` siguen correspondiendo a una sola pasada a 48 MHz.

### Pruebas de la segunda versión en PC

Se comprobaron 500 combinaciones de tamaño y alineación, los errores
de FIFO, CRC tardío y falta de progreso, y los 16 casos del modelo BURST.
Se probó además el rechazo de un descriptor de pantalla distinto al de
la placa. En ese arranque QEMU registró cero escrituras al selector de
capas y el lector completó las veinte pasadas. La comprobación de pantalla
se documenta en [la entrega a EDK2](DISPLAY_HANDOFF.md#entrega-de-pantalla-al-entrar-en-edk2).

Con varias máquinas y compilaciones en paralelo hubo esperas agotadas al
capturar la pantalla y lecturas que alcanzaron el límite de 165 segundos
en la etapa 29. Se conservaron esos intentos por separado y se repitieron
los casos completos con el medio sintético en memoria, sin ampliar los
límites del firmware. Los tiempos de QEMU no se usan como medidas de la
tarjeta física.

```sh
bash scripts/test_display_probe.sh
bash scripts/test_debug_log.sh
python3 scripts/run_sd_stream.py "$MODELO_BURST/build/qemu-system-aarch64" \
  .build/native/sd-burst-lab/OPPONATIVE.fd --case ok --reject-display
```

```sh
python3 scripts/compare_sd_reads.py evidence/msdc1-burst-v2-2026-12-26.json --table
```

## BURST con recepción DMA a 48 MHz

En BURST v2, recibir los datos ocupó 50,567 ms de los 51,32 ms por MiB de la
lectura sostenida. La mediana de ColorOS fue de 46,792 ms para esa petición.
Para medir el coste de recibir los datos mantuvimos el archivo, los intervalos,
los relojes, las seis mediciones de control y el orden de las veinte pasadas.
La variante `sd-dma-lab` usa DMA básico desde el controlador hacia páginas
privadas de EDK2. Las lecturas de 4 KiB y las pequeñas consultas de FAT32
conservan el lector PIO de BURST v2. Las imágenes de uso ordinario conservan
su configuración de lectura.

### Resultado en el teléfono

El 26 de diciembre de 2026, el CPH2205 completó las veinte pasadas con las
cuatro huellas de [ColorOS](#referencia-de-coloros-f72). La lectura sostenida
subió de 19,484 MiB/s en BURST v2 a **21,347 MiB/s** en este arranque. Quedó
a 0,10 % de la referencia. En la ventana de 64 MiB la diferencia fue de
0,28 % y el p99 fue 0,739 ms mayor. El prefijo y las lecturas aleatorias
superaron la mediana de velocidad de ColorOS en sus cinco pasadas.

Cada par muestra EDK2 / ColorOS F.72.

| Lectura | MiB/s | p50 (ms) | p95 (ms) | p99 (ms) | Máximo (ms) |
|---|---:|---:|---:|---:|---:|
| Inicio de 16 MiB | 19,701 / 19,058 | 3,163 / 3,286 | 3,197 / 3,360 | 3,199 / 3,485 | 3,417 / 117,594 |
| Aleatoria de 4 KiB | 6,401 / 5,886 | 0,621 / 0,673 | 0,731 / 0,769 | 0,781 / 0,809 | 1,064 / 1,282 |
| Ventana de 64 MiB | 21,341 / 21,401 | 46,854 / 46,758 | 46,863 / 46,904 | 47,706 / 46,967 | 47,905 / 51,101 |
| Sostenida de 256 MiB | 21,347 / 21,369 | 46,855 / 46,792 | 46,862 / 46,966 | 46,865 / 47,170 | 46,915 / 162,249 |

Las tasas son medianas de las cinco pasadas sin el tiempo de FNV. Los
percentiles agrupan las peticiones de las cinco pasadas por carga. Las
peticiones fueron de 64 KiB, 4 KiB, 1 MiB y 1 MiB, respectivamente. En
la carga aleatoria se mantuvo PIO. La comparación cubre este archivo y
esta tarjeta en un arranque de EDK2. Los tiempos incluyen el acceso por
FAT32, sin descontar la copia desde la zona privada de DMA.

El piloto de 2 KiB coincidió con PIO. El controlador completó 4 481 de
4 481 transferencias con guardas intactas. Hubo 9 356 comandos CMD18 y
el mismo número de paradas y consultas de estado. La pantalla mostró
`EVENT 00003000`, `FAULT CMD 0 INT 00000000`, etapa 30 y retorno a
13 MHz. Las medias de espera y copia por comando DMA fueron de 17 185 y
342 µs, respectivamente. La capa amarilla quedó fuera del informe.

Fastboot confirmó la restauración de `recovery`. Se verificaron el arranque
de ColorOS F.72, la batería al 100 % y los SHA-256 de `BOOTAA64.EFI` y
`boot.wim` sin cambios. Al terminar esta prueba se detiene la optimización
de la tarjeta para retomar WinPE. Este diagnóstico se detuvo antes del
cargador de Windows.

[Datos de las veinte pasadas](../evidence/msdc1-burst-dma-2026-12-26.json)

```sh
python3 scripts/compare_sd_reads.py evidence/msdc1-burst-dma-2026-12-26.json --table
```

### Qué habilita la transferencia

1. SEC comprueba el nodo de MSDC1 del CPH2205 y el direccionamiento de sus
   antecesores. Exige dos celdas de dirección y dos de longitud, `ranges`
   vacío en `/soc` y la región exacta de 64 KiB en `0x11240000`. Descarta
   cambios en la traducción, el uso de IOMMU o atributos de coherencia que
   el lector experimental no implementa. El árbol guardado del dispositivo
   cumple estas condiciones. La ausencia de una propiedad por sí sola no
   demuestra el funcionamiento del bus físico.
2. El lector exige SD de direccionamiento por bloque, cuatro líneas, el
   selector 4, la fuente de 192 MHz y High Speed ya verificado a 48 MHz.
   Lee cuatro sectores por PIO y los compara byte a byte con la primera
   transferencia DMA de 2 KiB. Solo entonces permite las cargas de 64 KiB y
   de 1 MiB. Cada MiB se divide en dos operaciones de 512 KiB.
3. Se reservan 130 páginas de servicios de arranque dentro del área existente
   de EDK2. El destino de DMA es fijo y las páginas permanecen asignadas hasta
   el reinicio. El lector valida la dirección, el modo básico y la longitud
   antes del arranque del motor. Los cuatro bits de dirección alta deben
   estar a cero. El lector coloca 4 KiB de patrones a cada lado del tramo.
4. Antes de recibir, se limpian e invalidan las líneas de caché. Tras el fin
   de datos, la parada confirmada del motor, la restauración de registros y
   CMD12/CMD13, se invalida la caché y se comprueban los patrones. Solo
   entonces se copia al destino de la petición. Un error o una discrepancia
   interrumpe la serie. Si no se confirma la inactividad del motor, `HOLD 1`
   bloquea nuevos comandos y cambios de reloj hasta el reinicio. Los patrones
   permiten detectar daños adyacentes. No hay aislamiento por IOMMU.

El código de este proyecto toma como referencias la
[asignación de MSDC1 en MT6779](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/0e1e01b9fb281b02d1f50f12ea475d881f3fafd5/arch/arm64/boot/dts/mediatek/mt6779.dts#L2288-L2293),
los [registros de control](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/0e1e01b9fb281b02d1f50f12ea475d881f3fafd5/drivers/mmc/host/mediatek/ComboA/msdc_reg.h#L656-L676),
los [eventos](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/0e1e01b9fb281b02d1f50f12ea475d881f3fafd5/drivers/mmc/host/mediatek/ComboA/msdc_reg.h#L554-L571),
el [inicio y parada](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/0e1e01b9fb281b02d1f50f12ea475d881f3fafd5/drivers/mmc/host/mediatek/ComboA/sd.c#L2469-L2534),
el [modo básico](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/0e1e01b9fb281b02d1f50f12ea475d881f3fafd5/drivers/mmc/host/mediatek/ComboA/sd.c#L2568-L2585) y los
[límites de transferencia del controlador de OPPO](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/0e1e01b9fb281b02d1f50f12ea475d881f3fafd5/drivers/mmc/host/mediatek/ComboA/mt6779/msdc_cust.h#L466-L480).

### Cómo interpretar los contadores

- Se esperan 4.481 transferencias. La primera compara cuatro sectores.
  Las otras 4.480 se reparten en 1.280 de 64 KiB, 640 de 512 KiB en W y
  2.560 de 512 KiB en L. En total son 3.440.644 sectores por DMA.
  Las 2.560 lecturas aleatorias de 4 KiB de R siguen por PIO.
- `FIRST` incluye la preparación hasta iniciar DMA. `DATA` incluye la
  espera, la restauración del motor, la invalidación, el control de límites y
  la copia. En PIO, `FIRST` sigue midiendo hasta la primera palabra recibida.
  `WAIT US` y `COPY US` son medias por transferencia DMA, incluida la inicial.
  Ya están incluidas en `DATA` para las cargas correspondientes.
- `GROUP WORDS` incluye las comprobaciones previas y las lecturas de metadatos
  al abrir y posicionar el archivo. Cada serie mide los sectores y el tiempo
  de sus propias peticiones. Las tasas excluyen el cálculo de FNV. La columna
  `WITHFNV` lo incluye de forma independiente.

### Cómo comprobar la variante en PC

El ejecutable ARM64 con SHA-256
`a92ae5be4ce814c424e43767c8f1107d774152b61489465e3623372b6d5310ab`
se probó en 19 escenarios y en un arranque adicional con perfil de pantalla
incompatible. En el caso completo el modelo registró 4.481 arranques, 4.481
paradas y 4.481 restauraciones del motor. Las cuatro huellas coincidieron con
las del archivo sintético. Con otra pantalla se registraron cero cambios
del selector de capas y se completaron las veinte pasadas.

El modelo también inyectó direcciones incorrectas, una finalización previa
al inicio, una lectura inicial distinta, una alteración fuera del destino,
CRC en la primera lectura larga, un error tardío de bus, espera agotada y
una parada sin confirmar. En este último caso quedó una transferencia
pendiente en el modelo hasta el reinicio. La comprobación exige que no haya
más comandos ni cambios del reloj. En las pruebas de PC con sanitizadores se
verificaron 29 fallos en la comparación inicial, 13 durante la carga y 24
variantes incompatibles del árbol de dispositivos.

El modelo añade una región de destino controlada en la RAM simulada y
acepta únicamente lecturas básicas a una dirección estable, con tamaños de
2, 64 o 512 KiB. Los datos proceden de una imagen FAT sintética. El registro
de QEMU recoge órdenes, sectores, activaciones y paradas independientemente de
las filas que EDK2 imprime en pantalla. QEMU no mide el rendimiento físico
ni reproduce el estado de las cachés o el bus eléctrico del teléfono.

```sh
bash scripts/test_msdc.sh
bash scripts/test_sd_profile.sh
NATIVE_SD_POWER_LAB=1 NATIVE_SD_FAST_READ_LAB=1 NATIVE_SD_STREAM_LAB=6 \
  bash scripts/build_native_firmware.sh
python3 scripts/build_ram_machine.py "$QEMU_ARCHIVE" "$MODELO_DMA" --dma
fd=.build/native/sd-dma-lab/OPPONATIVE.fd
qemu="$MODELO_DMA/build/qemu-system-aarch64"
python3 scripts/run_sd_stream.py "$qemu" "$fd" --jobs 3
python3 scripts/run_sd_stream.py "$qemu" "$fd" --case ok --reject-display
```

## Evidencia y límites actuales

- Android montó la tarjeta como vfat y permitió leer la cabecera de
  `EFI/BOOT/BOOTAA64.EFI`: PE ARM64 (`0xaa64`), aplicación UEFI (`10`). Esa lectura
  se hizo desde Android; no es una validación del lector EDK2.
- El perfil base de `OppoMsdcLib` enumera SDHC/SDSC a unos 382 kHz y lee
  con CMD17 en un bit a 6,5 MHz. La referencia de cuatro bits usa CMD17 a
  13 MHz. STREAM, RATE y PACE pueden activar CMD18 y PACE probó High
Speed a 48 MHz. Esos perfiles usan PIO. El diagnóstico `sd-dma-lab`
  añade [recepción DMA para bloques grandes](#burst-con-recepción-dma-a-48-mhz).
  El lector carece de comandos de escritura o borrado.
- `OppoSdDxe` comprueba el HOB de perfil y conserva el pinmux existente. Selecciona
  el reloj de MSDC1, prepara sus entradas en IOCFG_RM y publica Block I/O de solo lectura si la tarjeta
  responde. Los fallos se exponen mediante un protocolo de diagnóstico propio.
- La variante ARM64 `sd-read-lab` compiló y llegó físicamente al diagnóstico BDS.
  Su primer intento se detuvo en un error de CRC de respuesta a CMD8; no terminó
  la enumeración ni publicó Block I/O. El intento 16, con alimentación explícita,
  descubrió el filesystem FAT, abrió `BOOTAA64.EFI` y leyó sus primeros 4096 bytes
  desde la microSD en EDK2. Su encabezado ARM64 UEFI pasó la comprobación.
  Esa variante no ejecuta Windows.

## Primer intento físico (08)

La fotografía del propietario permite leer:

```text
SD PROFILE=SUCCESS BOARD=SUCCESS INIT=CRC ERROR PUBLISH=NOT STARTED
SD PADS=1 MISC=00000000 MODE16=11111111 MODE17=11111111 MODE1=00040000
SD SECTORS=0 LAST CMD=8 INT=00000400
```

El bit de interrupción `0x400` corresponde a error de CRC de respuesta. Es un
resultado del controlador, no prueba de una respuesta válida de la tarjeta ni
un diagnóstico concluyente de su causa. La siguiente revisión investigará el
muestreo y los retardos heredados. No se omitirá la comprobación CRC.

![Diagnóstico microSD: error CRC en CMD8](images/native-sd-read-lab-08.jpg)

![Contexto de la pantalla del mismo intento](images/native-sd-read-lab-08-context.jpg)

Ambas fotografías se conservaron sin recomprimir sus datos de imagen. Se
retiraron los metadatos de cámara, conservando orientación y perfil de color.
La segunda aporta contexto; su texto superior no permite otra conclusión SD.
Los resultados filtrados están en
[la evidencia física](../evidence/native-sd-read-lab-08-validation.json).

ADB volvió a detectar Android completo; después se restauró el recovery
original y se comprobó otra vez el arranque, con batería al 97 %. El observador
registró unos 196 segundos entre el informe de entrada y la detección de Android;
ese intervalo incluye LK, Android y sondeo USB. No mide los 90 segundos nativos
ni demuestra por sí solo el mecanismo exacto del reinicio.

La SEC valida las regiones de MSDC1, topckgen, infracfg y GPIO contra el FDT de
ese arranque antes de mapearlas como MMIO de dispositivo. No se inicializa MSDC0
ni se exploran otros discos desde el diagnóstico BDS. Los módulos genéricos
DiskIo, Partition y FAT de EDK2 suministran las capas de partición y filesystem;
el controlador específico MSDC y su enlace de plataforma son originales.

## Alimentación y pines

El FDT capturado en este CPH2205 declara MSDC1 en `0x11240000`, con suministro
VMCH desde `ldo5` y VMC desde `ldo3`, ambos bajo el regulador externo
`subpmic_ldo@64` del controlador I²C5. No son los reguladores principales MT6359.
La variante inicial conserva el estado de alimentación dejado por el cargador:
no escribe registros del regulador, no cambia voltaje y no adivina su chip.

El GPIO admite dos disposiciones documentadas para MSDC1. El controlador actual
solo prepara la disposición estándar observada en este OPPO; detecta y rechaza
la alternativa sin escribir sus pads, porque su banco no está validado aquí.
Un timeout de tarjeta por sí solo no identifica un problema de alimentación.

Los contratos de registros y reloj se investigaron en las fuentes públicas de
[OPPO MT6779, revisión fijada](https://github.com/oppo-source/android_kernel_oppo_mt6779/tree/0e1e01b9fb281b02d1f50f12ea475d881f3fafd5/drivers/mmc/host/mediatek/ComboA)
y su [controlador de relojes](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/0e1e01b9fb281b02d1f50f12ea475d881f3fafd5/drivers/clk/mediatek/clk-mt6779.c).
Son referencias de interfaces; no se importó su implementación.

## Comprobaciones de PC

Con `EDK2_HEADERS` apuntando a la dependencia base revisada:

```sh
bash scripts/test_msdc.sh
bash scripts/test_sd_binding.sh
bash scripts/test_sd_read.sh
bash scripts/test_sd_profile.sh
bash scripts/test_sd_power.sh
bash scripts/test_bds.sh
```

Las pruebas con ASan/UBSan cubren capacidad y direccionamiento SDHC/SDSC,
lecturas no alineadas, errores de CRC/timeout, esperas acotadas, exclusión de
escrituras y DMA, rechazo de perfiles no validados, readback de relojes y API
Block I/O. El diagnóstico de filesystem rechaza otras unidades y cabeceras PE
truncadas, de otra arquitectura o con offsets fuera del prefijo leído.
Son modelos de PC: no prueban señales eléctricas ni lectura física.

La segunda variante establece el muestreo común de lectura para SD legado y
limita el reintento de CMD8 a un segundo flanco de respuesta, únicamente después
de un CRC. Un segundo CRC o timeout detiene la enumeración; no se interpreta como
permiso para ignorar errores ni para reintentar lecturas de sectores fallidas.
También registra IOCON, CFG, PS y PAD_TUNE0 para comprobar el estado retenido.
La revisión compiló y pasó los modelos de PC; su prueba física mantuvo el error.

## Segundo intento físico (09)

![CMD8 mantiene CRC con ambos flancos](images/native-sd-read-lab-09.jpg)

La fotografía muestra el mismo resultado de perfil, placa e inicialización del
primer intento, y añade:

```text
SD IOCON BEFORE=00000000 ACTIVE=00000002 CFG=0200119B PS=00000002
SD CMD8 FIRST=CRC ERROR ATTEMPTS=2 PAD_TUNE0=00000000
```

El IOCON inicial ya estaba en cero; el alternativo tampoco resolvió el CRC.
PS no muestra altos en los bits de DAT/CMD. La foto no distingue entre entradas
inhabilitadas, alimentación ausente u otra condición eléctrica; no se concluye
la causa. La siguiente comprobación será la habilitación de entrada y el estado
de los pads específicos, antes de alterar reguladores. No se leyeron sectores.
La imagen conserva sus datos comprimidos; solo se retiraron metadatos personales.
Véase [la evidencia de este intento](../evidence/native-sd-read-lab-09-validation.json).

## Tercer intento físico (10): asociación de banco incorrecta

![Comprobación de pads detiene el diagnóstico](images/native-sd-read-lab-10.jpg)

```text
SD PROFILE=SUCCESS BOARD=DEVICE ERROR INIT=NOT STARTED PUBLISH=NOT STARTED
SD IES BEFORE=00003DEF AFTER=00003DFF SMT BEFORE=00000000 AFTER=00000000
SD PULLS PUPD=00000001 R0=00000000 R1=0000010F
```

La comprobación de lectura posterior a la escritura detuvo la preparación antes
de inicializar MSDC. `LAST CMD=4294967295` es el centinela de no iniciado, no un
comando enviado. El `CMD8 FIRST=SUCCESS` con cero intentos era un valor inicial
engañoso del diagnóstico; no hubo una respuesta CMD8 correcta.

La implementación de este intento tomó `0x11e70000` de un comentario del header
de referencia. Fue un error: el código del fabricante resuelve MSDC1 mediante
`mediatek,iocfg_rm`, y el árbol activo lo sitúa en **`0x11c20000`**. El banco
`0x11e70000` corresponde a `iocfg_lb`. Que una dirección exista en `reg` no prueba
su asociación con el periférico. La tabla de pinctrl de MT6779 ubica GPIO
134–139 en banco 1, consistente con `iocfg_rm` y sus máscaras IES/SMT/pulls.

Se conservará este resultado como evidencia histórica. La corrección debe
comprobar nombre compatible y rango en el FDT, usar el banco RM y restaurar los
valores originales si falla el readback. Este intento no valida alimentación,
enumeración SD, lectura de sectores ni Windows. Los modelos de PC no detectaban
la asociación equivocada porque simulaban los registros seleccionados.
Véase [la evidencia filtrada](../evidence/native-sd-read-lab-10-validation.json).

Las referencias primarias son el
[mapeo de recursos de MSDC](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/0e1e01b9fb281b02d1f50f12ea475d881f3fafd5/drivers/mmc/host/mediatek/ComboA/mt6779/msdc_cust.c)
y la [tabla pinctrl MT6779](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/0e1e01b9fb281b02d1f50f12ea475d881f3fafd5/drivers/pinctrl/mediatek/pinctrl-mt6779.c).

## Cuarto intento físico (11): banco RM correcto, CMD8 todavía con CRC

`OppoSdProfileMatches` comprueba el rol compatible, rango y alias de `iocfg_rm`
en el FDT antes de mapear **`0x11c20000`** como MMIO. El HOB distingue esta
comprobación de la validación anterior por direcciones. Se conservaron como
historia las fuentes y la fotografía del intento 10; su banco LB no debe usarse
como referencia SD.

El controlador conserva los bits ajenos de los registros RM. Si falla el
readback de los pads, intenta restaurar sus cinco valores originales y verifica
la restauración. El diagnóstico inicia CMD8 como `Not Started` y la operación
síncrona de Block I/O se serializa en TPL_CALLBACK. El mapa de SEC reserva un
terminador y deriva su capacidad del tamaño real del arreglo de protecciones.

El validador aceptó el FDT privado capturado del OPPO. Las pruebas con el lector
FDT real rechazaron el rol equivocado aunque el rango existiera, el alias LB,
otro controlador, eMMC, otra anchura y estados inválidos. La simulación de
Block I/O cubre tanto restauración correcta como rechazada. La variante ARM64
compiló y se ejecutó en el OPPO.
Véase [la validación de PC](../evidence/native-sd-read-lab-11-host-validation.json).

![Readback del banco RM correcto y CRC persistente en CMD8](images/native-sd-read-lab-11.jpg)

```text
SD PROFILE=SUCCESS BOARD=SUCCESS INIT=CRC ERROR PUBLISH=NOT STARTED
SD SECTORS=0 LAST CMD=8 INT=00000400
SD CMD8 FIRST=CRC ERROR ATTEMPTS=2
SD IES BEFORE=01FFFFFF AFTER=01FFFFFF SMT BEFORE=0000069F AFTER=000006BF
SD PULLS PUPD=00000B41 R0=00000480 R1=0000003F
SD PAD ROLLBACK=NOT STARTED
```

El readback de RM pasó; las entradas ya estaban habilitadas y los bits Schmitt
quedaron activados. No fue necesario restaurar los pads porque esa comprobación
no falló. Aun así, los dos flancos de respuesta dieron CRC y no se publicaron
sectores ni filesystem. Esta foto no demuestra que la tarjeta tenga alimentación.
Se investigará el acceso I²C5 al regulador externo mediante una consulta de sus
registros antes de plantear cambios de voltaje o habilitación.

Android volvió a estar completo unos 200 segundos después del informe de entrada,
intervalo que incluye el arranque y el sondeo USB. Se restauró el recovery
original y se verificó Android con batería al 99 %. La prueba comenzó al 100 %.
Véase [la evidencia física filtrada](../evidence/native-sd-read-lab-11-validation.json).

## Quinto intento físico (12): lectura I²C válida, restauración rechazada

La versión de la biblioteca original `OppoSdPowerLib` utilizada en el intento 12
consulta el chip y los registros VMC/VMCH. Esa variante no contiene una operación
de escritura de registros del regulador.
Usa PIO con un byte de índice y un repeated start; las únicas direcciones son
la PMU `0x34` para su identidad y LDO `0x64` para seis registros de estado.
La identidad debe tener el prefijo esperado antes de consultar LDO; cada byte
LDO se acepta únicamente con su CRC-8 válido. La máscara `valid` distingue los
valores realmente leídos de los campos que siguen sin validar.

El perfil FDT valida I²C5, su versión 2, FIFO de 8 bits, divisor 5, modo
push-pull, GPIO28/29 y los enlaces de suministro de MSDC1 a LDO3/LDO5.
SEC solo mapea la página de I²C5 cuando ese perfil coincide. El enlace comprueba
el pinmux y el reloj compartido sin modificarlos; puede habilitar y restaurar
exclusivamente la compuerta de I²C5. No toca DMA, otro bus ni el regulador principal.
Conserva la fuente del reloj y utiliza divisores de transferencia lentos.

La biblioteca rechaza un bus ocupado antes de escribir, limita las esperas y
restaura la configuración previa del controlador. Si no logra detener una
transferencia fallida o verificar la restauración, el diagnóstico marca el fallo.
No se interpreta una consulta fallida como prueba de que los rieles estén apagados.

Las pruebas de PC cubren diez escenarios de consulta, errores de CRC/NACK/timeout,
identidad incorrecta, bus ocupado y restauración fallida; además, 21 escenarios
del enlace de placa y nueve mutaciones nuevas del perfil de alimentación.
El FDT real capturado pasó el validador. La compilación ARM64 terminó en unos
12 segundos, con las fuentes sin cambiar durante el build. Esto no demuestra
lectura I²C física por sí solo; la fotografía siguiente sí permite observar
el resultado del intento 12.

![Consulta I²C con seis registros LDO válidos y fallo de restauración](images/native-sd-read-lab-12.jpg)

```text
SD PROFILE=SUCCESS BOARD=DEVICE ERROR INIT=NOT STARTED PUBLISH=NOT STARTED
SD POWER PROFILE=SUCCESS QUERY=SUCCESS RESTORE=DEVICE ERROR VALID=7F
SD I2C CLOCK=03030302 GATE=00000000 PINS=00111010 INT=0001 ADDR=64 REG=0F
SD PMIC ID=53 VMC=00/80/80 VMCH=00/80/25
```

`valid=7F` significa que la identidad de PMU y los seis bytes LDO se leyeron.
Cada byte LDO pasó CRC. Los bits de habilitación por software (`0x40`) y de
estado (`0x04`) están a cero en ambos registros de control 2 (`0x80`). Eso
describe el estado leído del regulador; no es una medida eléctrica de voltaje.
No se modificaron sus habilitaciones ni selectores de voltaje.

La restauración de la configuración I²C no pasó el readback. El guard detuvo
la fase antes de inicializar MSDC: el centinela de último comando y los cero
intentos CMD8 no son una nueva respuesta CRC de la tarjeta. No hay sectores,
filesystem ni Windows validados. La siguiente variante conservará ese guard y
mostrará el registro de restauración, el valor esperado y el observado para
investigar el desacuerdo sin omitir la comprobación.

El observador detectó Android completo unos 201 segundos después del informe de
entrada, incluyendo LK, Android y sondeo USB. Se restauró el recovery original
y se verificó Android con batería al 100 %. La fotografía conserva los datos
comprimidos originales, sin metadatos personales de cámara. Véase
[la evidencia física](../evidence/native-sd-read-lab-12-validation.json).

La variante 13 añade el registro exacto y sus valores esperado/observado al
diagnóstico de restauración, incluyendo un START que no se detenga y una
compuerta que no se restaure. Las pruebas de PC cubren esos reportes; compiló
para ARM64 en unos 12 segundos. Su composición está en
[la evidencia de compilación](../evidence/native-sd-read-lab-13-host-validation.json).

## Sexto y séptimo intentos (13–14): preservar HS sin reescribirlo

![El readback identifica HS: esperado 8000, observado 0000](images/native-sd-read-lab-13.jpg)

El intento 13 repitió las consultas válidas y mostró el desacuerdo:

```text
SD POWER PROFILE=SUCCESS QUERY=SUCCESS RESTORE=DEVICE ERROR VALID=7F
SD I2C RESTORE REG=00000030 EXPECTED=8000 OBSERVED=0000
```

El offset `0x30` es HS en esta versión del controlador. La consulta lo ponía en
cero y después intentaba reponer el valor retenido. No se ha establecido el
significado del bit `0x8000`; no debe declararse escribible ni ignorarse su cambio.
La variante 14 rechaza un modo HS activo y deja ese registro completamente sin
escribir, tanto durante la preparación como durante la restauración. Aun así,
su valor sigue formando parte del readback estricto. Las pruebas de PC reproducen
el valor retenido y comprueban que no haya ninguna escritura a HS.

![Restauración I²C correcta al conservar HS; SD continúa con CRC](images/native-sd-read-lab-14.jpg)

```text
SD PROFILE=SUCCESS BOARD=SUCCESS INIT=CRC ERROR PUBLISH=NOT STARTED
SD SECTORS=0 LAST CMD=8 INT=00000400
SD POWER PROFILE=SUCCESS QUERY=SUCCESS RESTORE=SUCCESS VALID=7F
SD PMIC ID=53 VMC=00/80/80 VMCH=00/80/25
SD I2C RESTORE REG=FFFFFFFF EXPECTED=0000 OBSERVED=0000
```

El centinela `FFFFFFFF` indica que no se encontró una diferencia de restauración.
La corrección sí pasó físicamente. Ambos bits de habilitación por software siguen
a cero; el próximo paso investigará el encendido de las dos salidas a 3,0 V,
según el contrato de MSDC, con lectura posterior y restauración ante fallo.
Ninguno de estos intentos escribe registros del regulador. No se ha leído un
sector ni se ha iniciado Windows. Las evidencias filtradas son
[13](../evidence/native-sd-read-lab-13-validation.json) y
[14](../evidence/native-sd-read-lab-14-validation.json).

El observador volvió a detectar Android completo en ambos intentos, unos 199 y
202 segundos después de sus informes de entrada, respectivamente; esos tiempos
incluyen LK, Android y sondeo USB. Tras cada intento se restauró el recovery
original y se verificó Android con batería al 100 %.

## Encendido VMC/VMCH (16): lectura física de la microSD conseguida

`NATIVE_SD_POWER_LAB=1` selecciona la variante separada `sd-power-lab`. El PCD
está desactivado por defecto. La consulta `OppoSdPowerInspect` conserva su
contrato sin escrituras LDO; la nueva operación explícita `OppoSdPowerEnable`
solo se usa cuando el FDT valida además los límites de voltaje de las dos salidas.
Un bit de HOB separado identifica esa comprobación. El perfil real del OPPO
declara 1,2–3,6 V para VMC y 2,7–3,6 V para VMCH.

La operación exige el estado deshabilitado observado, comprueba la identidad
del chip y guarda sus valores originales. Solo permite escribir `0x05`, `0x09`,
`0x0b`, `0x0c` y `0x0f` del esclavo LDO `0x64`. Los paquetes llevan CRC-8 y
padding según la interfaz documentada; cada cambio se comprueba con una lectura
protegida por CRC. No hay escritura de sectores, acceso a otros reguladores,
cambio del reloj compartido ni escritura a HS.

Los selectores se ajustan a 3,0 V mientras cada salida indica estar apagada.
Después se habilitan VMCH, detección de tarjeta y VMC, con esperas acotadas para
su estado de encendido. Si falla la aplicación, se intenta deshabilitar en orden
inverso y reponer los valores originales. Si no se confirma el apagado de una
salida, se conserva su selector de 3,0 V y se informa del fallo, sin cambiar su
voltaje mientras podría seguir activa. Un fallo de restauración I²C también
detiene MSDC, incluso si la aplicación de los rieles había terminado.

Los 21 escenarios de PC modelan paquetes exactos, estado inicial ajeno, CRC,
NACK, timeout, readback rechazado, estado de encendido que no llega, restauración
y la prohibición de cambiar un selector activo. El lector anterior conserva sus
11 casos; el enlace de placa pasó 26 casos y el FDT real fue aceptado, con cuatro
mutaciones nuevas de los límites de voltaje rechazadas. La composición ARM64
compiló en unos 27 segundos, con `PcdNativeSdPowerLab=TRUE` y
`PcdNativeSdBootLab=FALSE` verificados en AutoGen. La recuperación ante fallos
de alimentación sigue validada solo mediante modelos; no se inyectaron fallos
en el teléfono.
Véase [la validación de PC](../evidence/native-sd-power-lab-16-host-validation.json).

![Alimentación aplicada y encabezado ARM64 leído desde la microSD](images/native-sd-power-lab-16.jpg)

La fotografía del propietario muestra:

```text
SD POWER APPLY=SUCCESS ROLLBACK=NOT STARTED FAILURE REG=FFFFFFFF
SD ACTIVE VMC=C4/AA VMCH=C4/2A
SD FILESYSTEM DISCOVERY: SUCCESS
SD OPEN BOOTAA64.EFI: SUCCESS
SD FILE PREFIX: SUCCESS BYTES=4096
SD ARM64 UEFI HEADER VERIFIED FROM PHYSICAL MEDIA
SD READ LAB FINISHED; WINDOWS NOT LAUNCHED IN THIS VARIANT
```

Los controles `C4` incluyen los bits de habilitación y estado de encendido;
`AA` y `2A` son los selectores de 3,0 V de VMC y VMCH. Son lecturas de registros,
no medidas eléctricas. La restauración I²C no reportó diferencias. La foto
confirma acceso al filesystem y al prefijo del archivo desde el controlador
nativo, lo que implica lecturas de sectores correctas; no muestra el número
total de sectores ni demuestra la lectura completa del ejecutable, su firma o
su ejecución. No se escribió contenido en la tarjeta.

La prueba comenzó al 99 %. El observador detectó Android completo unos 201
segundos después del informe de entrada; ese tiempo incluye LK, Android y
sondeo USB. Después se restauró el recovery original y se verificó de nuevo
Android, con batería al 98 %. La foto conserva sus datos comprimidos y perfil
de color; se retiraron los metadatos personales de cámara. Véase
[la evidencia física filtrada](../evidence/native-sd-power-lab-16-validation.json).

Los contratos se investigaron en el
[controlador I²C de OPPO](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/0e1e01b9fb281b02d1f50f12ea475d881f3fafd5/drivers/i2c/busses/i2c-mtk.c),
su [mapa de registros](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/0e1e01b9fb281b02d1f50f12ea475d881f3fafd5/drivers/i2c/busses/i2c-mtk.h)
y la [interfaz MT6360 LDO](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/0e1e01b9fb281b02d1f50f12ea475d881f3fafd5/drivers/misc/mediatek/pmic/mt6360/ldo/mt6360_ldo_i2c.c).
Se usaron para investigar interfaces; no se incorporó su implementación.
Véase [la validación de PC del intento 12](../evidence/native-sd-read-lab-12-host-validation.json).

## Primer intento de cargar la aplicación EFI (17)

![La lectura funciona y LoadImage devuelve Access Denied](images/native-sd-boot-lab-17.jpg)

Con los controles de alimentación y arranque activados, la tarjeta volvió a
permitir acceso FAT y lectura del prefijo ARM64. La llamada normal a `LoadImage`
devolvió `Access Denied`. BDS conservó ese error y no llamó a `StartImage`.
Esta prueba no demuestra ejecución de Windows Boot Manager. El observador
detectó Android completo unos 201 segundos después del informe de entrada,
incluyendo LK, Android y sondeo USB. Se restauró el recovery original y se
verificó Android con batería al 98 %, igual que al comienzo. La foto conserva
los datos de imagen comprimidos y el perfil de color, sin metadatos personales.
Véanse [la composición de PC](../evidence/native-sd-boot-lab-17-host-validation.json)
y [la observación física](../evidence/native-sd-boot-lab-17-validation.json).

La inspección de la revisión fijada de
[SecurityStub de EDK2](https://github.com/tianocore/edk2/blob/b03a21a63e3bd001f52c527e5a57feddb53a690b/MdeModulePkg/Universal/SecurityStubDxe/Defer3rdPartyImageLoad.c)
identificó un requisito que faltaba en nuestro BDS: las imágenes externas al
firmware se aplazan con `EFI_ACCESS_DENIED` antes de señalar `EndOfDxe`. Nuestro
código aún no señalaba ese evento. Esto identifica una causa en la composición;
la corrección necesita otra ejecución física para comprobar su efecto.

La variante 18 señala `EndOfDxe` y después `ReadyToBoot`, una vez
conectados los controladores y antes de cargar la aplicación de la tarjeta.
Comprueba creación, señalización y cierre de cada evento. Cualquier error
detiene la carga y libera la ruta del archivo. `LoadImage` continúa por los
servicios y manejadores de seguridad habituales; sus rechazos siguen impidiendo
`StartImage`. Los 23 escenarios de PC comprueban esa secuencia, los seis fallos
de eventos y los rechazos de seguridad, además de los casos anteriores.
La prueba base de BDS mantiene sus 14 escenarios aprobados. La composición ARM64
compiló en unos 27 segundos, con los controles de lectura, encendido y arranque
activados y las fuentes sin cambios durante el build. Son modelos y compilación
de PC, separados de la observación del propietario que sigue. Véase
[la composición del intento 18](../evidence/native-sd-boot-lab-18-host-validation.json).

## Pantalla azul breve y apagado comunicado por el propietario (18)

El propietario informó que vio brevemente una pantalla azul que identificó como
Windows Boot Manager y letras rojas que no pudo capturar. Después aclaró que el
OPPO **se apagó y tuvo que encenderlo con el botón**. No se obtuvo una fotografía,
código de error ni resultado legible de `LoadImage` o `StartImage`. Se registra
como un indicio de ejecución del cargador comunicado por el propietario, sin
convertirlo en una validación completa de Boot Manager, WinPE o el kernel.

El observador ADB detectó Android completo unos 181 segundos después del informe
de entrada. Ese intervalo incluye la intervención manual, LK, Android y sondeo
USB; **no es un retorno automático ni prueba del temporizador de 90 segundos**.
Se restauró el recovery original al volver el propietario y se verificó Android
con batería al 98 %. La siguiente fase debe distinguir una solicitud runtime de
apagado del reset del laboratorio y dar tiempo para leer el diagnóstico. Véase
[la observación filtrada del intento 18](../evidence/native-sd-boot-lab-18-validation.json).

## Captura de la solicitud de apagado (19)

La variante de arranque SD añade un diagnóstico original antes de ejecutar
`ResetSystem`: muestra tipo, estado EFI y la acción solicitada, mantiene la
pantalla 15 segundos y luego conserva la llamada PSCI original. El tipo
`EfiResetShutdown` sigue solicitando apagado; los otros tipos conservan la ruta
de reset existente. No se convierte un apagado en reinicio.

La captura solo se arma si se pudo registrar la notificación de
`ExitBootServices`. Esa notificación la desactiva antes de entrar en runtime,
para evitar accesos posteriores a direcciones físicas de pantalla. Si falla
el registro, se conserva el reset normal sin captura. Durante la pausa se
excluyen interrupciones; el renderizador propio y la espera del contador no
utilizan Boot Services ni asignan memoria. El resto de variantes conserva el
comportamiento anterior.

`OppoBootLogLib` reutiliza los glifos originales de la bitácora mediante una
API separada de uso previo a `ExitBootServices`. Dibuja en la parte inferior,
conservando el centro de una posible pantalla de error del cargador. Los 16
casos de reset de PC verifican tipo PSCI, captura limitada y exclusión después
de `ExitBootServices`; seis casos de memoria protegida comprueban el dibujo y
el rechazo de estado inválido u ocupado. Las pruebas anteriores del logger
en SEC y DXE core también siguen aprobadas. El formateador de estos modelos
está simulado; el firmware usa PrintLib de EDK2. La composición ARM64 compiló
en unos 33 segundos. Se comprobó en AutoGen del controlador runtime que la
captura está activada en esta variante. Véase
[la validación de PC del intento 19](../evidence/native-sd-boot-lab-19-host-validation.json).

![Pantalla azul con texto ilegible y solicitud de apagado UEFI capturada](images/native-sd-boot-lab-19.jpg)

La fotografía muestra una pantalla azul, regiones negras donde se esperaba
texto y el informe original en rojo. Se aceptan como legibles `TYPE=2` y
`REQUEST=POWER OFF`: es una solicitud de apagado por `ResetSystem`, distinta
del reset frío que pide el temporizador de BDS. No se acepta como verificado
el hexadecimal de estado, el título del cargador ni su código de error. La
foto no permite concluir que sea un pantallazo del kernel de Windows.

Por la ruta de ejecución, el archivo EFI previamente inspeccionado y esa
solicitud de apagado, se infiere que llegó a ejecutarse el cargador de la
tarjeta, muy probablemente Windows Boot Manager. La identidad visible y el
error exacto siguen pendientes. Tampoco se ha validado el arranque de WinPE ni
se ha establecido la causa de los defectos gráficos. La duración física de la
pausa no se midió con esta foto.

ADB detectó Android completo unos 131 segundos después del informe de entrada,
con motivo `usb`. No se confirmó el método de encendido en este intento; ese
registro no prueba retorno automático. Se restauró el recovery original y se
verificó Android con batería al 99 %; la prueba comenzó al 98 %. La foto conserva
los datos comprimidos sin metadatos personales. Su orientación de origen era
inválida (`0`); se sustituyó solo esa etiqueta por orientación normal (`1`),
sin girar ni recomprimir píxeles. Véase
[la evidencia física](../evidence/native-sd-boot-lab-19-validation.json).

El propietario pidió detener las pruebas mientras cargaba el teléfono que utiliza
como cámara y después reanudó la sesión. El siguiente paso será obtener el error
legible del cargador y los resultados de carga/entrada antes de atribuir una causa
o afirmar un arranque del sistema operativo.

## Panel ampliado y memoria convencional (20)

El informe previo al reset usa los mismos glifos originales a escala doble,
blancos sobre un panel negro en la parte inferior. La bitácora compartida pasa
a revisión 2 y conserva una copia del avance del cargador en su página de RAM
reservada. La captura runtime solo dibuja esa copia: sigue sin llamar a Boot
Services ni asignar memoria al apagarse.

BDS toma una observación acotada de `GetMemoryMap` antes de `LoadImage` y otra
antes de `StartImage`. Suma únicamente `EfiConventionalMemory`, valida tamaños,
versión y desbordamientos, y libera su buffer. El valor corresponde al instante
con ese pequeño buffer asignado, anterior a entrar en la aplicación; no mide la
memoria restante cuando esta solicita apagarse. Un fallo de observación se
registra como tal y no altera los controles de carga ni seguridad. Esta variante
conserva el pool inicial de 64 MiB.

Campos del panel:

| Campo | Interpretación |
| --- | --- |
| `EFI STATUS` | Estado recibido por `ResetSystem`; no debe confundirse con un código NTSTATUS de Windows |
| `STAGE=1` | Antes de `LoadImage` |
| `STAGE=2` | `LoadImage` retornó; `LOAD` conserva su resultado |
| `STAGE=3` | Se llamó a `StartImage` y todavía no retornó |
| `STAGE=4` | `StartImage` retornó; `RETURN` conserva su resultado |
| `RETURN` en etapa 3 | Valor `EFI_NOT_STARTED` que significa que aún no se registró un retorno |
| `MAP` | Resultado de la última observación del mapa |
| `FREE SNAPSHOT` | MiB enteros de memoria convencional en esa observación; se interpreta únicamente si `MAP` fue correcto |

Las pruebas de PC pasan 33 escenarios SD/EFI, incluidos mapas malformados,
fallos de asignación y suma con desbordamiento. Ocho casos de framebuffer con
memoria protegida comprueban los límites del panel ampliado, el traspaso de
campos y los estados inválidos. Las regresiones SEC y DXE core siguen aprobadas.
Estos modelos no confirman el estado EFI real ni la memoria libre del OPPO.

![Informe ampliado: apagado durante StartImage, carga y mapa correctos](images/native-sd-boot-lab-20-reset.jpg)

Las fotos de la ejecución física permiten leer `TYPE=2 REQUEST=POWER OFF`,
`EFI STATUS=0000000000000000`, `STAGE=3 LOAD=0000000000000000`,
`RETURN=8000000000000013`, `MAP=0000000000000000` y `FREE SNAPSHOT=52 MIB`.
La carga fue correcta y la aplicación seguía dentro de `StartImage` cuando
solicitó apagado. El valor de `RETURN` es nuestro marcador `EFI_NOT_STARTED`:
todavía no se había registrado un retorno. **No es un error de Windows**.
Tampoco el estado cero de `ResetSystem` revela por qué el cargador se apagó.

Los 52 MiB corresponden a memoria convencional antes de entrar en la aplicación,
no a la memoria libre al apagarse. No prueban ni descartan una asignación fallida
posterior. Este intento no confirma `EFI_OUT_OF_RESOURCES`, un código NTSTATUS,
WinPE ni ejecución del kernel. La identidad de Boot Manager sigue sustentada
por la inspección del archivo y la ruta de ejecución, no por un título legible.

![Contexto completo de la pantalla azul y las regiones de texto ilegibles](images/native-sd-boot-lab-20-context.jpg)

El siguiente diagnóstico se centrará en el texto oculto por rectángulos negros.
Los signos `?` al final de las líneas del panel son un defecto del renderizador
propio al recibir retornos de carro del formateador, separados de la pantalla
azul del cargador. ADB detectó Android completo unos 134 segundos después del
informe de entrada, con motivo `usb`; no se confirmó el método de encendido,
por lo que no se afirma retorno automático. Se restauró el recovery original
y se verificó Android con batería al 100 %. Las dos fotografías conservan sus
píxeles comprimidos, orientación y perfil de color, sin metadatos personales.
Véanse [la compilación y pruebas de PC](../evidence/native-sd-boot-lab-20-host-validation.json),
[la evidencia física filtrada](../evidence/native-sd-boot-lab-20-validation.json)
y [la revisión de las fotos](../evidence/native-sd-boot-lab-20-photos.json).

## Diagnóstico de opacidad (21)

La captura previa al apagado ajusta a `0xff` el byte superior de cada píxel
visible, conservando todos los bits RGB y el relleno de las filas. Solo se
ejecuta cuando `StartImage` sigue activo y la captura anterior a
`ExitBootServices` está armada. No cambia el modo GOP, registros del controlador
de pantalla, política de carga ni la solicitud PSCI de apagado. Después muestra
`ALPHA FIX`, número de píxeles ajustados, y `COLOR`, cuántos de ellos contenían
RGB distinto de cero. Son recuentos diagnósticos, no confirmación de la causa.

La hipótesis es que el byte reservado que escribe la aplicación pueda estar
siendo interpretado como opacidad por la pantalla heredada. Si los glifos RGB
ya existen en el framebuffer, este diagnóstico podría volverlos visibles al
final. No se añade una reparación permanente durante la ejecución del cargador
ni se afirma compatibilidad gráfica completa. También se omiten los retornos
de carro que introducía el formateador en las líneas del panel propio.

Once casos con memoria protegida en PC verifican que el ajuste no modifica RGB,
padding ni estado inválido/ocupado, es idempotente y conserva los píxeles ya
opacos. Se comprueban también la traza ausente y CRLF; el formateador sigue
simulado. Las regresiones SEC y DXE core pasan con sanitizadores. La variante
ARM64 compiló en unos 29 segundos;
véase [la evidencia de PC](../evidence/native-sd-boot-lab-21-host-validation.json).

![Pantalla de recuperación de Windows: memoria insuficiente para crear el ramdisk](images/native-sd-boot-lab-21-context.jpg)

La fotografía física permite leer `Recovery`, el mensaje de memoria insuficiente
para crear un dispositivo ramdisk y **`Error code: 0xc0000017`**. Con la ruta EFI
de la tarjeta y la inspección previa de `bootmgr.exe`, se confirma la pantalla de
recuperación de Windows Boot Manager. No es un pantallazo del kernel ni prueba
de arranque de WinPE. No se ha medido el tamaño o requisito de contigüidad de la
asignación que falló; EDK2 conserva el pool de 64 MiB, no los 6 GiB físicos.

![Informe del ajuste de opacidad y de la solicitud de apagado](images/native-sd-boot-lab-21-reset.jpg)

El panel muestra `ALPHA FIX=139171 COLOR=139171`. Esos píxeles tenían color RGB
pero no opacidad completa; al modificar solo el byte superior, el texto antes
oculto se hizo legible. Esto demuestra un problema de opacidad en esa captura,
sin validar todavía una solución permanente para GOP o el controlador físico.
Se mantienen `TYPE=2 REQUEST=POWER OFF`, estado EFI cero, etapa 3, carga correcta,
marcador de retorno `EFI_NOT_STARTED`, mapa correcto y observación previa de
52 MiB. El estado de apagado no es el código de error de Windows.

ADB detectó Android completo unos 132 segundos después del informe de entrada,
con motivo `usb`. El método de encendido no se confirmó por separado; no se
afirma retorno automático. Se restauró el recovery original y se verificó
Android al 100 % de batería. Las fotografías conservan los píxeles comprimidos,
orientación y perfil de color, sin metadatos personales. Véanse
[la evidencia física](../evidence/native-sd-boot-lab-21-validation.json) y
[la revisión de las fotografías](../evidence/native-sd-boot-lab-21-photos.json).

## RAM adicional para el ramdisk (22 y 23): preparación en PC

El código propio añade un plan opcional dentro de `0x80000000..0x100000000`,
sin ampliar ni mover el pool inicial de 64 MiB, la pila o la página de bitácora.
Revalida el plan temprano, exige RAM declarada sin bancos solapados y descuenta
todas las reservas fijas redondeadas a páginas. Si hay nodos sin resolver,
desbordamientos o conflictos con imagen/pool, rechaza el plan sin modificar
la salida. Las reservas dinámicas del sistema operativo siguen sin asignarse.

Con el FDT capturado, la inspección de PC produce cuatro tramos:

| Base | Tamaño |
| --- | --- |
| `0x80000000` | `0x3ff00000` |
| `0xbff40000` | `0x30000` |
| `0xbfff0000` | `0xf000` |
| `0xc0000000` | `0x40000000` |

Suman 2 146 693 120 bytes, unos 2047 MiB adicionales. Es una propuesta con una
dirección de FDT suministrada para la inspección, no una medición del handoff
nativo futuro. SEC recalcula las exclusiones con el FDT y su dirección reales
en cada arranque. Solo entonces publica los tramos libres mediante HOBs de
memoria del sistema y los mapea como RAM con caché. Las reservas y el framebuffer
mantienen su tratamiento anterior. No se está entregando toda la RAM física ni
realizando una prueba de estrés de DRAM.

El control `NATIVE_EXTRA_MEMORY_LAB=1` está desactivado por defecto y requiere
`NATIVE_SD_BOOT_LAB=1`. Trece fallos de entrada mantienen intacta la salida;
32 comparaciones contra un bitmap de páginas verifican cobertura sin solapes,
reservas desordenadas y límites. También pasan los casos originales del plan
temprano y el FDT privado con sanitizadores; la biblioteca compila para ARM64.
La composición 22 compiló pero **no se probó en el teléfono**: se detectó que
su temporizador de 90 segundos podía cortar la lectura del ramdisk.

La composición 23 usa un plazo de laboratorio de 1800 segundos solo cuando
está activo ese control. Las demás variantes conservan 90 segundos. El BDS
incluye exactamente una marca con el plazo elegido; el inspector la extrae
del ejecutable y el empaquetador rechaza un manifiesto que declare otro plazo.
Se mantienen el evento y la comprobación alternativa del contador, sin afirmar
que rescaten una excepción o un controlador bloqueado. Pasan 28 escenarios
de BDS para ambos plazos y 15 pruebas de contenedores/transporte, incluidas
marcas ambiguas y manifiestos inconsistentes.

La inspección de solo lectura desde Android midió 562 366 404 bytes para el WIM
de la tarjeta; no se publica ese archivo. El controlador SD actual trabaja en
PIO de un bit, por lo que su lectura puede tardar varios minutos. La memoria
y el arranque de WinPE siguen pendientes de una prueba física de esta variante.
Véanse [la compilación 22 sin ejecución física](../evidence/native-sd-boot-lab-22-host-validation.json)
y [la compilación 23 con plazo de 1800 segundos](../evidence/native-sd-boot-lab-23-host-validation.json).

La sesión 23 se escribió únicamente en recovery y Fastboot confirmó la solicitud
de entrada directa, sin Android intermedio, con batería verificada al 100 %.
El propietario comunicó pantalla negra y después estuvo ausente: al volver
encontró Android y no pudo observar si apareció Windows. El observador ADB de
solo lectura detectó Android completo a los 1168,863 segundos, con motivo `usb`.
Ese dato no identifica la etapa nativa alcanzada ni la causa del retorno.
No hay foto ni valores de `MAP/FREE`: la RAM adicional, la lectura del WIM y el
arranque de WinPE continúan sin confirmar. Al retomar la sesión se restauró el
recovery original y se verificó Android con batería al 99 %.

El archivo WIM y el reloj SD de un bit permiten calcular un mínimo teórico de
unos 12 minutos para leerlo completo; las demoras de PIO, comandos y filesystem
pueden aumentarlo. Ese cálculo no mide el progreso del intento en curso y la
pantalla negra por sí sola no distingue lectura de bloqueo.

## Lectura SD de cuatro bits (24): verificada en el teléfono

`NATIVE_SD_FAST_READ_LAB=1`, desactivado por defecto y limitado a los laboratorios
SD, habilita una negociación propia de SDR de cuatro bits a 13 MHz. La fuente
verificada de 26 MHz, la tensión y los pads se conservan. No se selecciona el
modo High Speed ni UHS. El reloj cero del divisor legacy divide esa fuente por
dos, según el [contrato MSDC de la referencia OPPO fijada](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/0e1e01b9fb281b02d1f50f12ea475d881f3fafd5/drivers/mmc/host/mediatek/ComboA/sd.c).
No se ha importado su implementación.

El lector comprueba `TRAN_SPEED` de CSD, lee los ocho bytes de SCR con CRC,
exige aceptación de `APP_CMD` y soporte de cuatro bits, y negocia `ACMD6` antes
de cambiar el ancho del host. Lee de vuelta ancho y divisor; compara byte por
byte cuatro sectores con muestras tomadas antes en un bit. Un error de protocolo,
CRC o datos invalida la sesión hasta una reinicialización completa. Se mantienen
PIO, `CMD17`, almacenamiento de solo lectura y rechazo de DMA/escrituras.
Las especificaciones simplificadas están publicadas por la
[SD Association](https://www.sdcard.org/downloads/pls/).

La variante 24 mide un prefijo de 16 MiB de `sources/boot.wim`, usando un buffer
de 64 KiB y como máximo 1024 lecturas. Registra bytes, contador, KiB/s y una
huella FNV-1a original. La medida incluye filesystem y cálculo de la huella;
no es ancho de banda puro del bus, una firma criptográfica ni una validación
de todo el WIM. Se obtuvo privadamente una referencia del mismo prefijo desde
Android mediante ADB de solo lectura, sin publicar el contenido ni la identidad
de la tarjeta. Esta primera variante tiene el arranque de Windows y la RAM
adicional desactivados: comprobará lectura e integridad antes de combinarlos.

Pasan modelos SDHC/SDSC, once fallos de negociación, ocho codificaciones de
velocidad CSD, CRC tardío y las regresiones anteriores con sanitizadores.
Quince escenarios del benchmark comprueban lecturas cortas, límites, cierre,
fallos y envoltura del contador, con una comprobación independiente de la
huella de una secuencia de ceros. Los 33 casos SD/EFI anteriores también pasan.
ARM64 compiló en unos 24 segundos; véase
[la composición y pruebas de PC](../evidence/native-sd-fast-read-lab-24-host-validation.json).

![Lectura física de cuatro bits y benchmark del prefijo del WIM](images/native-sd-fast-read-lab-24.jpg)

La foto del propietario confirma `fast=SUCCESS`, ancho 4, reloj de 13 MHz,
máximo CSD de 25 MHz y muestras de sectores verificadas. El filesystem, la
apertura de `BOOTAA64.EFI` y su cabecera ARM64 UEFI también pasan. El benchmark
leyó 16 777 216 bytes a **1141 KiB/s**, con 186 627 222 ticks a 13 MHz: unos
14,356 segundos. Su FNV `c0952962189313d4` coincide con la referencia privada
obtenida desde Android. Esto comprueba ese prefijo, sin afirmar integridad de
todo el WIM ni una aceleración medida respecto al modo anterior.

Si el ritmo se mantuviera, los 562 366 404 bytes del WIM tardarían unos ocho
minutos en leerse. Es una extrapolación; no incluye una medida de descompresión
o del arranque de Windows. La variante 24 no lanzó Windows ni habilitó RAM
adicional. ADB detectó Android completo a los 200,323 segundos, con motivo
`reboot`; ese tiempo incluye el arranque Android y no mide el temporizador BDS.
Se restauró el recovery original y se verificó Android al 100 %.
Véanse [el resultado físico](../evidence/native-sd-fast-read-lab-24-validation.json)
y [la revisión de la fotografía](../evidence/native-sd-fast-read-lab-24-photo.json).

## Aplicación EFI de la tarjeta

### Combinación de lectura rápida y RAM adicional (25): nuevo error de Windows

La variante 25 combina los controles ya existentes de alimentación SD,
lectura de cuatro bits, arranque EFI y RAM adicional. Usa las mismas fuentes
nativas de la prueba 24, con otros valores de PCD comprobados en los archivos
generados para SD, BDS, Runtime y SEC. Compiló para ARM64 en unos 27 segundos;
el manifiesto y el ejecutable BDS coinciden en un plazo de 1800 segundos.

Se escribió únicamente en recovery y se solicitó entrada directa, sin Android
intermedio, con batería al 100 %. Después de varios minutos de pantalla negra,
el propietario fotografió la pantalla Recovery de Windows con **0xc0000225**
y un mensaje de error inesperado. Esta vez no aparece el error anterior de
memoria insuficiente para crear el ramdisk.

![Nuevo error de Windows tras el intento con RAM adicional](images/native-sd-fast-boot-lab-25-error.jpg)

La [foto del diagnóstico de apagado](images/native-sd-fast-boot-lab-25-context.jpg)
muestra mapa correcto y **2100 MiB convencionales libres** antes de entrar al
cargador, frente a los 52 MiB anteriores. Confirma memoria adicional visible
en UEFI; no es una medición de memoria libre durante el fallo ni una prueba de
estrés de esos tramos. Se mantienen carga EFI correcta, etapa 3 y solicitud
`TYPE=2 REQUEST=POWER OFF` con estado EFI cero. El marcador de retorno
`EFI_NOT_STARTED` significa que `StartImage` seguía activo, no que sea el error
de Windows. La captura cambió la opacidad de 130 708 píxeles con RGB distinto
de cero. WinPE y su kernel siguen sin arranque verificado.

[Microsoft define 0xc0000225 como STATUS_NOT_FOUND](https://learn.microsoft.com/en-us/openspecs/windows_protocols/ms-erref/596a1078-e883-4972-9bbc-49e60bebca55).
El código por sí solo no identifica el objeto, archivo, dispositivo o servicio
que falta; no demuestra que el BCD esté dañado ni identifica un controlador.
El intento 25 todavía carecía de tablas ACPI/SMBIOS y de servicios de tiempo completos,
que forman parte de los [requisitos de firmware de Windows](https://learn.microsoft.com/en-us/windows-hardware/drivers/bringup/uefi-requirements-that-apply-to-all-windows-platforms).
Son limitaciones conocidas, sin atribuirles todavía este fallo concreto.

ADB detectó Android completo a los 562,592 segundos, con motivo `usb`. No se
confirmó por separado cómo lo encendió el propietario, por lo que no se afirma
retorno automático. Se restauró el recovery original y se verificó Android al
100 %. Véanse [la composición](../evidence/native-sd-fast-boot-lab-25-host-validation.json),
[el resultado físico](../evidence/native-sd-fast-boot-lab-25-validation.json)
y [la revisión de las fotos](../evidence/native-sd-fast-boot-lab-25-photos.json).

La inspección posterior de solo lectura obtuvo una copia privada del WIM de
562 366 404 bytes. 7-Zip 25.01 probó sus 7564 archivos sin errores de datos,
con una advertencia de recuentos de referencias inconsistentes. Se pudo extraer
`Windows/System32/Boot/winload.efi` y comprobar su máquina PE ARM64; coincide
con la otra copia en `Windows/System32`. La metadata declara WindowsPE
10.0.19041.662, una imagen de arranque y compresión LZX. Esto no prueba que el
cargador de Windows acepte el WIM ni que el lector nativo haya leído todo sin
alteraciones.

El BCD está presente en `EFI/Microsoft/Boot/BCD`. Su contenido incluye las
rutas esperadas de WIM, SDI y `winload.efi`, y esos archivos se localizaron.
Todavía no se han decodificado las asociaciones activas de sus dispositivos:
las API de lectura del host no aceptaron la copia del hive. No se cambió el
BCD de la tarjeta ni se concluye que ese rechazo del host sea el fallo del
teléfono. Véase [la inspección filtrada](../evidence/sd-winpe-media-inspection-25.json).

### Reset de SD y contadores del cargador (26): resultado físico

La revisión encontró que el controlador incrementaba `MediaId` en cada
`Reset`, incluso sin sustituir la tarjeta. Un cliente que conserve el ID
anterior recibe entonces `EFI_MEDIA_CHANGED`. La corrección conserva el ID
cuando el medio estaba disponible y coinciden identidad y capacidad después
de reinicializarlo. Si cambian o reaparece tras una indisponibilidad, cambia
el ID; un reset fallido no anuncia un nuevo medio listo. La identidad opaca
se conserva solo en RAM, sin registrarla ni exponerla en el protocolo de
diagnóstico. Es la separación entre reset y cambio de medio descrita por
[Block I/O de UEFI](https://uefi.org/specs/UEFI/2.11/13_Protocols_Media_Access.html).

Una regresión de PC falló con el código anterior y pasa con la corrección.
También pasan ambos modos de reset conservando el ID, cambio de cada una de
las cuatro palabras de identidad, capacidad distinta, fallo y recuperación,
renegociación rápida y rechazo de publicación cuando falla esa negociación.
Se mantienen las pruebas MSDC SDHC/SDSC y CRC con sanitizadores. No se ha
demostrado que Windows llame a ese reset ni que sea la causa de `0xc0000225`.

El panel de apagado del siguiente candidato conserva ocho líneas y añade
`SD READ`, `ERR`, `SD RESET`, `FAIL` y `CHANGE`. Los contadores se reinician al
entrar en `StartImage` y solo cuentan mientras el hijo sigue activo: el
benchmark previo queda excluido. `SD READ` suma bytes de solicitudes correctas,
incluidas posibles relecturas; no demuestra avance único del WIM. `ERR` retiene
el primer error de Block I/O, sin identificar un archivo que falte por encima
de esa capa. Los contadores saturan sin desbordarse y solo usan la página RAM
de diagnóstico. La captura final sigue normalizando opacidad y esperando
15 segundos, aunque las dos líneas de contadores sustituyen su texto anterior.
Los modelos de logger SEC y núcleo, once casos del panel con páginas protegidas,
el alcance de los contadores y su saturación pasan con ASan/UBSan. La variante
ARM64 compiló en 24,211 segundos, con los controles SD/boot/RAM comprobados y
plazo de 1800 segundos validado en el ejecutable empaquetado; véase
[la composición 26](../evidence/native-sd-reset-trace-lab-26-host-validation.json).
La sesión ya se escribió únicamente en recovery y solicitó entrada directa,
sin Android intermedio, con batería al 100 %. Después de la pantalla negra,
las fotos muestran otra vez Recovery de Windows con **0xc0000225**.

![Contadores SD del intento 26](images/native-sd-reset-trace-lab-26-reset.jpg)

El panel confirma `SD READ=540M`, `ERR=0`, `SD RESET=0`, `FAIL=0` y `CHANGE=0`,
además de mapa correcto, 2100 MiB libres antes del cargador y petición de apagado
desde la etapa 3. No se registró reset de Block I/O durante el hijo activo,
por lo que la corrección del ID no se ejercitó en esta ventana. Los 540 MiB
redondeados son solicitudes correctas acumuladas, con metadatos y posibles
relecturas: no prueban lectura única, integridad o descompresión del WIM completo.
No se registró error de Block I/O que explique el error de Windows.

La [foto del error](images/native-sd-reset-trace-lab-26-error.jpg) sigue sin
mostrar un archivo o servicio concreto que falte. WinPE y su kernel permanecen
sin arranque verificado. El propietario reconectó USB e indicó que Android
estaba iniciando; no se afirma retorno automático. El observador detectó Android
a los 2146,333 segundos, con motivo `usb`: incluye el intervalo desconectado y
no mide la ejecución del temporizador nativo. Se restauró el recovery original
y se verificó Android con batería al 99 %.
Véanse [el resultado físico](../evidence/native-sd-reset-trace-lab-26-validation.json)
y [la revisión de las fotos](../evidence/native-sd-reset-trace-lab-26-photos.json).

La siguiente revisión se centra en las tablas y servicios de plataforma que
faltan en la composición nativa. La [inspección filtrada de prerrequisitos](../evidence/acpi-platform-prerequisites-26.json)
reúne CPU, GICv3, temporizador y PSCI del FDT capturado como base para código
propio. Es inspección de PC: no instala ACPI/SMBIOS, no prueba el hardware de
esas tablas ni atribuye todavía el `0xc0000225` a su ausencia.

### Intento combinado con ACPI (32): pantalla de bugcheck Windows

La variante combinada suministra las tablas ACPI propias después de validar
de nuevo el FDT/GIC y el contrato CPU/PSCI. El intento SD se bloquea si falla
el perfil, la publicación o la lectura posterior. La primera foto confirma SD
correcta, cuatro bits a 13 MHz y el prefijo ARM64 del cargador. Después de varios
minutos en negro, la foto final muestra **SYSTEM_PTE_MISUSE**, una pantalla de
parada de Windows, en lugar de la pantalla Recovery capturada antes.

La entrada del kernel se infiere de ese tipo de pantalla y no se trazó con un
depurador. WinPE no completó el arranque; faltan los parámetros del bugcheck y
su pila para identificar la causa. El propietario indicó reinicio automático a
Android unos cinco segundos después; se restauró el recovery original y se
comprobó Android al 99 %. Véase [el resultado y ambas fotos](ACPI.md#resultado-físico-del-intento-32).

### Captura de diagnóstico (33): IO1_INITIALIZATION_FAILED

El siguiente diagnóstico conserva exactamente el firmware nativo del intento 32.
En PC se preparó una copia privada del WIM cuyo único archivo de contenido vivo
modificado es `Windows/System32/config/SYSTEM`. El registro recibe dos DWORD en
`ControlSet001\Control\CrashControl`: `DisplayParameters=1` y `AutoReboot=0`.
Se intenta mostrar los parámetros de la parada y conservarla en pantalla; estos
ajustes no corrigen `SYSTEM_PTE_MISUSE` ni prueban su causa.

La herramienta propia `scripts/prepare_winpe_crash_hive.py` usa libhivex para
escribir una copia nueva y python-registry como lector independiente. Comprueba
todas las claves y los bytes/tipos de sus valores antes de aceptar el resultado;
conserva el origen y rechaza una salida existente o un hive que no sea SYSTEM.
No accede al registro del PC, a teléfonos ni a particiones. Las dependencias son
herramientas genéricas de host; sus implementaciones no se incorporan al port.

Microsoft documenta [DisplayParameters](https://support.microsoft.com/en-us/topic/stop-error-information-isn-t-displayed-on-the-blue-screen-in-windows-216528fb-94fd-11a2-2675-398ecf5cc237)
para Windows 8/8.1 y [AutoReboot](https://learn.microsoft.com/en-us/troubleshoot/windows-client/performance/configure-system-failure-and-recovery-options)
para Windows 10. El kernel ARM64 de este WinPE contiene el nombre
`DisplayParameters`. La foto final contiene filas hexadecimales parcialmente
ocultas junto a la cámara, sin valores completos que se puedan transcribir con
fiabilidad. La pantalla quedó detenida, con el texto `You can restart`, conforme
al informe del propietario y compatible con AutoReboot deshabilitado.

La validación de PC comprobó 12 233 claves y 30 025 valores del hive original,
el WIM de origen y el actualizado con wimlib, y la extracción del hive actualizado.
Un segundo listado con 7-Zip comparó 8 322 entradas vivas y solo encontró cambiado
SYSTEM. La actualización por anexado retiene un recurso sin referencia con el
contenido del SYSTEM anterior, identificado por 7-Zip como `DELETED`; no es un
archivo nuevo del filesystem de WinPE. Los WIM y el registro permanecen privados.
Véase [la validación de host](../evidence/winpe-crash-parameters-lab-33-host-validation.json).
La copia diagnóstica se verificó en la tarjeta y el intento se lanzó con batería
al 100 %. El propietario informó texto, pantalla negra y después un icono de
carga de Windows momentáneo; este último no tiene captura fotográfica.

![Estado SD intermedio del diagnóstico 33](images/native-winpe-crash-parameters-lab-33-read.jpg)

La [foto revisada](../evidence/winpe-crash-parameters-lab-33-photo.json) confirma
perfil, inicialización y publicación SD correctos, cuatro bits a 13 MHz, apertura
del cargador y lectura de su prefijo de 4096 bytes. No muestra Windows ni las
líneas anteriores de ACPI o de carga/ejecución EFI; tampoco contiene parámetros
del bugcheck. Se retiraron los metadatos personales conservando orientación,
perfil de color y los datos comprimidos de la imagen sin recomprimirlos.

![Parada Windows IO1_INITIALIZATION_FAILED del intento 33](images/native-winpe-crash-parameters-lab-33-bugcheck.jpg)

Las [dos fotos finales revisadas](../evidence/winpe-crash-parameters-lab-33-bugcheck-photos.json)
confirman **IO1_INITIALIZATION_FAILED**; el
[detalle del texto](images/native-winpe-crash-parameters-lab-33-bugcheck-detail.jpg)
permite leer el nombre. Microsoft lo identifica como
[bugcheck 0x69](https://learn.microsoft.com/en-us/windows-hardware/drivers/debugger/bug-check-0x69--io1-initialization-failed),
un fallo de inicialización del sistema de E/S. El valor numérico procede de esa
referencia, no de una lectura completa del diagnóstico superior de la foto.
No hay volcado ni pila que identifiquen el componente responsable.

El código de parada cambió respecto a `SYSTEM_PTE_MISUSE` del intento 32, pero
esta única comparación no demuestra que se haya corregido el fallo anterior
ni que falte un controlador concreto. La ejecución del kernel se infiere de la
pantalla de parada, sin traza independiente de su entrada. WinPE aún no llegó a
un entorno utilizable y Windows 11 desde microSD sigue pendiente.

El propietario confirmó Android después de recibir las instrucciones de
reinicio forzado. El observador detectó arranque completo con motivo `PowerKey`
a los 931,936 segundos desde el informe de entrada: incluye LK, Windows, la
espera y Android, y no mide el plazo de BDS ni prueba retorno automático.
Se restauró el recovery original, se comprobó Android al 100 % y se repuso el
WIM original en la tarjeta verificando su SHA-256. La copia diagnóstica queda
conservada con otro nombre. Véase [el resultado físico y la restauración](../evidence/winpe-crash-parameters-lab-33-validation.json).

La revisión del plan de memoria con el FDT capturado también encontró el
framebuffer cubierto por una reserva `EfiReservedMemoryType`, sin solapamiento
con las cuatro regiones de RAM adicional. Es una evaluación de PC con dirección
de FDT suministrada, no una captura del mapa que recibió Windows. Continúa
pendiente la revisión del pitch real y del traspaso de memoria/caché; no se han
falseado las dimensiones del GOP ni atribuido el bugcheck a PowerVR.

### Inspección de E/S en PC (34)

Se revisó el SYSTEM original sin modificarlo y se resolvieron los archivos de
sus 54 servicios de arranque. Los 54 están presentes en el WIM y sus cabeceras
PE extraídas indican ARM64. Esto comprueba presencia y arquitectura; no prueba
su carga efectiva, firma aceptada, compatibilidad ni enlace con hardware.
Entre ellos hay seis servicios específicos de Qualcomm. No se desactivaron ni
se atribuye el fallo a su presencia.

Para la inspección estática se obtuvo el PDB correspondiente del servidor
público de Microsoft. Coinciden el GUID, la edad de DBI y los RVA de tres
funciones exportadas con el kernel extraído. La edad del stream Info es 5 y la
de DBI es 1; no se confunden ambos campos. Los binarios, símbolos y desensamblado
permanecen privados y no se incorporó su implementación al port.

La ruta revisada comprueba el resultado booleano de `IoInitSystem` y, si falla,
llama a `KeBugCheck(0x69)` con parámetros cero. Por ello, `DisplayParameters`
por sí solo no identifica la subetapa de E/S en esa ruta. Es inspección estática,
no una traza de la ejecución del OPPO. Todavía falta capturar el estado interno
del fallo o una pila válida del teléfono.

También se compararon copias privadas del WIM original y del diagnóstico 33
en QEMU ARM64 con firmware AAVMF genérico, GICv3, EL2 habilitado y 4096 MiB.
Ambas terminaron en **IRQL_NOT_LESS_OR_EQUAL**; el diagnóstico dio el mismo
nombre con uno y cuatro núcleos. Se verificó mediante lectura FAT completa que
los WIM de los discos virtuales conservan los SHA-256 de sus fuentes. La VM no
reproduce el hardware del OPPO y ninguna comparación llegó a un WinPE utilizable.
El resultado no certifica el medio ni explica el `IO1` físico; tampoco permite
culpar a los dos ajustes de CrashControl del error común de la simulación.

Las máquinas de esta comparación ya están detenidas. No hubo operaciones sobre
el teléfono, cambios de firmware ni una nueva medición de batería. Se prepara
una referencia oficial ARM64 independiente antes de elegir otra prueba física.
Véase [el registro filtrado de inspección y simulación](../evidence/winpe-io-inspection-34.json).

### Referencia oficial de WinPE ARM64 (35)

Se obtuvo un medio independiente del complemento WinPE enlazado por la
[página oficial de ADK](https://learn.microsoft.com/en-us/windows-hardware/get-started/adk-install).
Se comprobaron Authenticode del bootstrap y del cargador, los tamaños y SHA-1
de los CAB contra el manifiesto del bootstrap firmado, y los 89 archivos
extraídos. No se ejecutaron ni instalaron el bootstrap o los MSI.
El paquete de archivos de arranque declara `10.1.26100.9457`; el WIM realmente
contiene Windows PE ARM64 `10.0.26100.1` y `BOOTAA64.EFI` declara
`10.0.28000.367`. Se conservaron los archivos suministrados por el kit sin
sustituir el cargador ni modificar el WIM; esto no declara un WIM completamente
actualizado. Las imágenes y binarios permanecen privados.

En QEMU `virt`, GICv3, Cortex-A76, un núcleo y 4096 MiB, el medio llegó a la
consola y ejecutó `ver`: **Microsoft Windows [Version 10.0.26100.1]**. La
configuración que lo consiguió arranca en EL1, con EL2 deshabilitado para la
CPU y llamadas SMC disponibles. El intento anterior con EL2 habilitado no
alcanzó esa consola. No se modificaron registros o memoria del invitado para
forzar el avance. La lectura FAT completa de los 89 archivos del disco virtual
coincide con las fuentes; el disco era de solo lectura, sin red ni acceso a
dispositivos físicos. La VM ya está detenida. Esta simulación no reproduce
MT6779 ni prueba que WinPE funcione en el teléfono.

Para la prueba física se conservó exactamente el firmware nativo de los
intentos 32/33. Se verificaron los 89 archivos nuevos en la microSD y se
preservaron las carpetas originales, con huellas de sus 681 archivos.
La entrada a recovery se solicitó con batería al 100 %.

![Logo Windows del intento 35](images/native-winpe-clean-reference-lab-35-logo.jpg)

![Detalle IRQL_NOT_LESS_OR_EQUAL del intento 35](images/native-winpe-clean-reference-lab-35-bugcheck-detail.jpg)

Las [fotos revisadas](../evidence/winpe-clean-reference-lab-35-photos.json)
documentan el logo de Windows y después **IRQL_NOT_LESS_OR_EQUAL**, con
**What failed: ntoskrnl.exe**. Microsoft identifica este nombre como
[bugcheck 0xA](https://learn.microsoft.com/en-us/windows-hardware/drivers/debugger/bug-check-0xa--irql-not-less-or-equal),
por un acceso inválido a memoria a un IRQL elevado. Ese número procede de la
referencia; la foto no muestra sus cuatro parámetros ni una pila. El nombre del
kernel por sí solo no identifica el componente responsable. Tampoco se puede
equiparar esta parada con las de la simulación 34 por compartir el nombre.

El propietario necesitó Encendido + Volumen arriba y confirmó Android. El
observador registró arranque completo con motivo `PowerKey` a los 682,131
segundos desde el informe de entrada; incluye LK, Windows, espera y Android.
Se restauró el recovery y se repusieron los 681 archivos originales de la
tarjeta, verificando todos sus SHA-256; el medio oficial queda conservado con
otro nombre. La batería final fue 100 %. No hay entorno WinPE utilizable ni
arranque de Windows 11 comprobado en el OPPO.
Véase [el resultado de PC, ejecución física y restauración](../evidence/winpe-clean-reference-lab-35-validation.json).

El aviso Orange State heredado de LK permanece visible en la foto del logo.
El propietario pidió retirarlo de la presentación de UEFI/Windows. Sigue
pendiente identificar su composición o superficie en el handoff; no se ha
verificado una limpieza ni se ha cambiado el estado de bloqueo del bootloader.

### Inspección y ruta de carga EFI

Una copia privada leída mediante ADB `exec-out` mide 1 538 888 bytes. Su cabecera
indica ARM64 y aplicación UEFI; su recurso de versión la identifica como
**Boot Manager**, `bootmgr.exe`, versión `10.0.19041.662`, de Microsoft. El recurso
no equivale a verificar una firma digital. La imagen declara unos 1,73 MiB en
memoria y una reserva de pila de 1 MiB; esos números no son un requisito total
de RAM para Windows PE. Véase [la inspección](../evidence/sd-windows-loader-inspection.json).
No se publica la copia del ejecutable ni contenido de la tarjeta.

La ruta experimental de BDS ya separa `LoadImage` y `StartImage` con la ruta de
esa microSD y conserva el resultado exacto de cada servicio. Está desactivada
por defecto y no se ejecutó en las pruebas físicas de lectura. Solo considera
el dispositivo SD de este controlador, después de leer una cabecera ARM64 UEFI.
Los archivos se cierran antes de cargar; el cargador recibe la identidad del
filesystem SD, en vez de una copia del ejecutable en memoria. Un rechazo de
seguridad no llega a `StartImage`. Una aplicación que retorna no se descarga dos veces.

La ruta pasó 16 escenarios de PC, incluyendo otros discos excluidos, cabeceras
inválidas, fallos de carga, rechazo de seguridad, falta de memoria para la ruta y
retorno de la aplicación. Compiló para ARM64 en `sd-boot-lab` con ambos PCD
activados, mientras el FD del intento físico 14 tiene el PCD de boot en falso.
Esto es validación de PC; el resultado posterior comunicado por el propietario
en el intento 18 se documenta por separado arriba.
Véase [la evidencia de compilación del cargador](../evidence/native-sd-boot-host-validation.json).
La [especificación UEFI](https://uefi.org/specs/UEFI/2.11/07_Services_Boot_Services.html#image-services)
define esas operaciones y la carga desde un filesystem. Los
[requisitos de Windows sobre SoC](https://learn.microsoft.com/en-us/windows-hardware/drivers/bringup/uefi-requirements-that-apply-to-all-windows-platforms)
incluyen servicios de firmware y tablas de plataforma que aún no se han
validado aquí. Ver una pantalla del cargador no demostraría que WinPE o su
kernel puedan completar el arranque.

Durante la inspección se detectó que `adb shell -T` alteraba los bytes LF del
archivo en este equipo. La cabecera inválida fue rechazada; `exec-out` conservó
el PE válido. Los métodos de captura binaria ahora utilizan esa vía, con pruebas
de bytes NUL/CR/LF y el mismo mínimo de batería. Los diagnósticos nativos MSDC
no utilizan ADB para leer la tarjeta.

Para compilar esta variante, se añade `NATIVE_SD_READ_LAB=1` al entorno de
`scripts/build_native_firmware.sh`. Su salida se separa en
`.build/native/sd-read-lab/`; no sustituye el FD anterior de Shell. El script
solo compila. Las imágenes y los informes con identificadores permanecen privados.

La variante `sd-read-lab` muestra resultados y solicita reset a los 90 segundos,
sin lanzar Shell ni Windows. `NATIVE_SD_BOOT_LAB=1` selecciona el modo separado
`sd-boot-lab` e incluye las capas SD. Para conservar el encendido comprobado en
el intento 16 también se requiere `NATIVE_SD_POWER_LAB=1`; ambos controles están
desactivados por defecto. No debe confundirse la compilación con una prueba
física del cargador. La ruta y el plazo exactos del retorno siguen sin
medir. La batería mínima sigue siendo 20 % antes de cada fase física.


## Captura de parámetros sobre la referencia oficial (38)

El intento 37 conserva el medio oficial del 35 y vuelve a mostrar
`SYSTEM_PTE_MISUSE`, con Orange State aún visible. La foto no muestra los
cuatro parámetros del fallo; el resultado y la restauración están en
[la validación física del 37](../evidence/display-clean-boot-lab-37-validation.json).

Se preparó una copia privada de ese WinPE oficial para obtener información
del bugcheck, manteniendo exactamente el firmware del 37. El WIM
original se conserva. Entre las 17 533 rutas del WIM, solo cambian los datos
de `Windows/System32/config/SYSTEM`; los hashes y tamaños de los demás
archivos permanecen iguales. Un lector de registro independiente comprueba
que no hay cambios en otras claves o valores. `DisplayParameters` pasa de
ausente a `1`; `AutoReboot` ya era `0` y conserva ese valor. No se modifican
los datos del kernel, controladores o cargadores EFI.

La copia arrancó en la misma VM genérica EL1/SMC usada para la referencia:
ejecutó `ver` y mostró `Microsoft Windows [Version 10.0.26100.1]`. Una consulta
dentro de ese WinPE confirmó los dos valores de CrashControl. Se leyeron y
verificaron los 89 archivos del disco FAT virtual; QEMU terminó con código `0`.
Es una validación de PC y no demuestra un WinPE utilizable en el OPPO ni
que se haya corregido la causa del bugcheck físico.

Véase [la preparación de PC del 38](../evidence/winpe-reference-parameters-lab-38-host-validation.json).


### Resultado físico y cierre solicitado por el propietario

![Pantallazo SYSTEM_PTE_MISUSE del intento 38](images/native-winpe-reference-parameters-lab-38-bugcheck.jpg)

![Detalle de las filas hexadecimales parcialmente ocultas](images/native-winpe-reference-parameters-lab-38-bugcheck-detail.jpg)

Las [dos fotografías revisadas](../evidence/winpe-reference-parameters-lab-38-photos.json)
confirman `SYSTEM_PTE_MISUSE`. Se ven filas hexadecimales en la esquina superior
izquierda, pero el borde redondeado y la cámara ocultan partes de los números.
No se acepta una transcripción completa de los cuatro parámetros ni una causa
del fallo. El propietario confirma que utilizó los botones para reiniciar.
ADB detectó Android completo a los 560,756 segundos desde el informe de entrada
y registró `usb` como motivo de arranque; ese dato no sustituye el relato del
reinicio forzado ni mide el tiempo de carga del kernel.

A petición del propietario se terminó la sesión y se restauró únicamente
el recovery original. Fastboot confirmó la escritura y Android volvió a
arrancar, con batería al 100 %. La microSD conserva activa la copia de
diagnóstico; los 681 archivos originales comprobados antes del intento
siguen preservados en el respaldo separado de la tarjeta. No se ejecutó
la restauración del medio después de la petición de solo restaurar recovery.
El objetivo WinPE utilizable y después Windows 11 ARM sigue sin cumplirse;
el trabajo queda en pausa por solicitud del propietario.

Véase [el resultado físico y el estado de cierre del 38](../evidence/winpe-reference-parameters-lab-38-validation.json).

## Reservas estáticas en el arranque ACPI (39)

Windows no recibe el árbol de dispositivos que LK entrega a EDK2. En el
perfil ACPI, el firmware conserva las reservas estáticas en el mapa UEFI
como `EfiReservedMemoryType`. Los rangos del FDT y del initrd siguen siendo
`EfiBootServicesData`. Se mantienen los mapeos de SEC del intento 38 para
aislar el cambio de propiedad de esas páginas.

Sobre la [captura del árbol del OPPO](../evidence/runtime-linux-observations.json),
dos reservas de registros cambian de tipo: `log_store` y `gz-log`, 129 páginas
en total. Pasaron las pruebas del planificador con ASan y UBSan, la compilación
ARM64 y la comprobación del empaquetado privado. Al comparar los 26 módulos
con el firmware del 38, SEC fue el único con cambios además del reajuste de las
direcciones de carga. Antes del arranque se verificaron en Android los hashes
de los 89 archivos de WinPE del intento 38 en la tarjeta. El plan de PC no
determina la causa de `SYSTEM_PTE_MISUSE`.

### Resultado físico del intento 39

![Consola de WinPE en el OPPO](images/native-winpe-reserved-memory-lab-39-console.jpg)

Las [dos fotos revisadas](../evidence/winpe-reserved-memory-lab-39-photos.json)
muestran una ventana de `cmd.exe` sobre el fondo de WinPE. El interior de la
consola aparece vacío y el aviso Orange State sigue visible. Es la primera
captura del entorno de usuario de WinPE desde la microSD física del OPPO.
Quedan por comprobar la ejecución de comandos y la entrada interactiva.

El propietario informó que la pantalla seguía igual y que el hub USB parecía
estar sin alimentación. No se midió VBUS ni se confirmó la enumeración del
teclado. El observador ADB confirmó que Android volvió a completar su inicio.

### Diagnóstico de `Startnet.cmd` (40)

Se preparó una copia privada del mismo medio con dos marcas de consola. La
primera se imprime antes de `wpeinit` y ejecuta `ver` automáticamente. La
segunda muestra el código de retorno de `wpeinit`. La verificación del WIM
comparó 17 533 rutas y detectó cambios en el contenido de un solo archivo,
`Windows/System32/startnet.cmd`. El empaquetado también ajustó los metadatos
de ese archivo y separó su vínculo con la copia en WinSxS, cuyo contenido se
conservó. Entre los 89 archivos del medio solo difiere `sources/boot.wim`.

En la VM ARM64 EL1/SMC, el script mostró la versión `10.0.26100.1`,
`wpeinit` devolvió `0` y apareció el prompt `X:\Windows\System32>`. La
salida se obtuvo automáticamente, sin entrada de teclado. El objetivo de
la prueba física es localizar la etapa alcanzada en el OPPO con el mismo
firmware del 39. Antes de solicitar el arranque se verificaron los 89 hashes
de la microSD y la presencia de las 681 rutas del respaldo original. Se guardó
una copia verificada del WIM del 38 para poder restaurarla.

En la primera prueba física del 40, Fastboot aceptó entrar en recovery sin
reescribir la partición. El propietario vio el menú de recovery de ColorOS.
Android volvió a completar el arranque y el hash del WIM activo seguía
coincidiendo con la copia del 40. Esta entrada no probó WinPE. La imagen
vigente de recovery no era legible desde el usuario de ADB, por lo que no se
determinó si Android había restaurado automáticamente el recovery original.
La inspección del firmware original F.72 sí encontró el servicio de arranque
`vendor_flash_recovery` y su script de restauración. Comprueba el hash de
recovery y puede reconstruirlo desde `boot` con el parche del fabricante.
Los tamaños y hashes esperados coinciden con los respaldos del OPPO.

En el segundo intento se volvió a escribir el recovery verificado del 39 y
se solicitó la entrada directa desde Fastboot. La foto muestra
`OPPO WinPE ARM64 Startup Diagnostic`, el título que establece
`Startnet.cmd` justo antes del primer `echo`. El cuerpo de la ventana quedó
vacío según las fotos y el propietario. El título acredita que se ejecutó
parte del script. La salida de `ver` y el resultado de `wpeinit` siguen sin
confirmarse en el OPPO. [Evidencia fotográfica](../evidence/winpe-startnet-marker-lab-40-photos.json)

Durante el logo de Windows apareció el aviso de EDK II
`ConvertPages: range … covers multiple entries`. El arranque avanzó hasta
la consola después del aviso. Su relación con la salida en blanco sigue
sin establecerse. Tras la prueba se verificó por ADB que Android completó
el arranque. El observador inicial había agotado su plazo antes de esa
verificación.

### Diagnóstico por título de consola (41)

La variante del WIM conserva `wpeinit` y añade cuatro etapas al título. Las
dos primeras rodean el primer `echo`. La tercera muestra el resultado de
`ver` leído de un archivo temporal y se imprime antes del segundo `echo`
y de `wpeinit`. La cuarta añade el código de retorno de `wpeinit`.

La comprobación de 17 533 rutas del WIM detectó un único cambio de datos,
en `Windows/System32/startnet.cmd`, y conservó los metadatos comparados.
La VM ARM64 EL1/SMC mostró `OPPO PE41 4 WPEINIT=0` con la versión
`10.0.26100.1` en el título y llegó al prompt.

Antes de la prueba física se verificaron los 89 archivos activos de la
microSD y se guardó el WIM anterior para restaurarlo. Fastboot confirmó que
se volvió a escribir el recovery del 39 y aceptó el arranque directo.

En la repetición del intento 41, la foto del OPPO muestra
`OPPO PE41 3 BEFORE WPEINIT` con `Microsoft Windows [Version 10.0.26100.1]`.
El resultado de `ver` se leyó del archivo temporal y llegó al título. Es la
primera confirmación de ese comando en WinPE desde la microSD física de este
proyecto. El cuerpo de la consola seguía vacío. El propietario informó que el
título quedó en la etapa 3 y que reinició el equipo. ADB confirmó el regreso
a Android. La captura deja por distinguir si el segundo `echo` o `wpeinit`
impidió que apareciera la etapa 4. Queda pendiente la entrada interactiva.
[Evidencia fotográfica](../evidence/winpe-startnet-title-lab-41-photo.json)

![El título de WinPE muestra el resultado de ver en el OPPO](images/native-winpe-startnet-title-lab-41-stage3.jpg)

### Llamada directa a `wpeinit` (42)

Esta variante elimina el segundo `echo` del intento 41. `Startnet.cmd`
muestra `3 CALLING WPEINIT` e invoca `wpeinit.exe` inmediatamente después,
redirigiendo su salida a un archivo temporal del disco RAM. La etapa 4
muestra el código de salida. La revisión de 17 533 rutas del WIM encontró
un solo archivo con contenido distinto, `Windows/System32/startnet.cmd`.
El atributo de archivo disperso de ese script pasó a normal al reempaquetarlo.

La VM ARM64 EL1/SMC mostró la versión `10.0.26100.1`, el título
`OPPO PE42 4 WPEINIT=0` y el prompt.

En el OPPO, la captura del arranque físico desde microSD muestra
`OPPO PE42 4 WPEINIT=0 - Microsoft Windows [Version 10.0.26100.1]`.
El título confirma que `ver` se ejecutó y que `wpeinit` devolvió `0`.
El interior de la ventana sigue vacío. Queda por comprobar si la consola
dibuja el texto de su búfer y si recibe entrada del teclado. Tras la prueba,
el observador ADB confirmó que Android completó su arranque.
[Evidencia fotográfica](../evidence/winpe-wpeinit-redirect-lab-42-photo.json)

![Título del intento 42 con el código de retorno de wpeinit](images/native-winpe-wpeinit-redirect-lab-42-stage4.jpg)

### WinPE ARM64 con GRAIN y DMA (43)

El intento 43 combina el [mapa de GRAIN](HARDWARE_VALIDATION.md#grain-en-el-cph2205),
el traspaso de pantalla de SEC y el lector de [BURST con DMA](#burst-con-recepción-dma-a-48-mhz).
Arranca el `BOOTAA64.EFI` original de la misma microSD, sin opciones de Linux.
El mapa conserva las exclusiones anteriores. El barrido de 730 900 KiB debe
completarse antes de continuar. No se amplían los rangos de RAM.

[El control del WIM](../OppoReno5LitePkg/Drivers/OppoBdsDxe/SdWinPe.h) coteja
la cabecera de 4 KiB a 13 MHz y la huella de los primeros 16 MiB leídos por
PIO a 24 MHz y DMA a 48 MHz. Un desacuerdo, una guarda alterada o un fallo
del piloto de 2 KiB impide llamar a `LoadImage`. La huella FNV compara lecturas.
El SHA-256 del archivo completo se comprueba por separado. La cifra
`PE43 WIM KIBPS` cronometra solo las dieciséis lecturas rápidas de 1 MiB.
`PE43 EFI KIB` separa la memoria general por encima y por debajo de la
dirección de 4 GiB. `FREE` cuenta solo las páginas convencionales de ese momento.

El lector se mantiene activo para Boot Manager y Winload. En
`ExitBootServices` el controlador invalida su instancia y comprueba que
el motor está detenido antes de ceder las páginas privadas. El disco `X:`
de WinPE se ejecuta en RAM. Para demostrar acceso posterior a la microSD
hace falta identificar el medio dentro de Windows y leer datos de él.

[Startnet.cmd](../scripts/winpe/startnet.cmd) guarda `ver` y el código de
`wpeinit` en `X:`. [OppoPe43](../scripts/winpe/Probe.c) mide la RAM con
`GlobalMemoryStatusEx`, comprueba una fila de celdas de consola, enumera
unidades y dispositivos de entrada y pinta un panel Win32. La banda blanca
y azul se verifica por separado de la lectura de celdas. `V` vuelve a
ejecutar `ver` y marca la intervención. `F2` deja el prompt abierto.
Tras 120 segundos sin intervención, se solicita `wpeutil reboot`.
La espera de BDS antes del inicio del cargador es de 12 segundos. Si se
rechaza el arranque o regresa el cargador, se pide el reinicio tras 60 segundos.

#### Comprobaciones del 43 en la PC

Con EDK2 y las herramientas de la máquina virtual ya preparados, la prueba
sintética se puede repetir sin archivos de Microsoft.

```bash
NATIVE_SD_BOOT_LAB=1 NATIVE_SD_POWER_LAB=1 NATIVE_SD_FAST_READ_LAB=1 \
NATIVE_EXTRA_MEMORY_LAB=1 NATIVE_SD_ACPI_BOOT_LAB=1 NATIVE_OS_RAM_LAB=1 \
NATIVE_WINPE_LAB=1 bash scripts/build_native_firmware.sh
python3 scripts/build_ram_machine.py "$QEMU_ARCHIVE" "$BUILD_DIR" --winpe
python3 scripts/run_winpe_lab.py "$BUILD_DIR/build/qemu-system-aarch64" \
  .build/native/sd-winpe-lab/OPPONATIVE.fd --jobs 3
```

El cargador sintético verifica 393 sectores adicionales, incluidos 392 por
DMA y el último por PIO, y comprueba el cierre del lector antes de pedir un
reinicio. Nueve casos de fallo detuvieron la carga y reiniciaron el invitado.
El caso de motor atascado conservó el búfer en cuarentena hasta el reinicio.

Las pruebas privadas con WinPE usaron la imagen del 42. La [herramienta
de preparación](../scripts/winpe/prepare.py) comprobó los 89 archivos del
medio y las 17 533 rutas del WIM original. Solo cambió
`Windows/System32/startnet.cmd` y se añadió `Windows/System32/OppoPe43.exe`,
compilado con [clang-cl y el SDK de Windows](../scripts/winpe/build_probe.ps1).
No se distribuyen binarios ni imágenes del sistema.

Dos arranques del modelo CPH2205 en EL1 directo, con ocho CPU virtuales
Cortex-A76 y Cortex-A55 respectivamente, mostraron `WPEINIT=0`, el panel,
4 220 592 KiB físicos, páginas de 4 KiB y solo `X:`. Ambos terminaron después
de la cuenta atrás. Dos ensayos previos con transición de EL2 a EL1 se
detuvieron en el logotipo durante el intervalo observado. La causa sigue
abierta. Los tiempos de la máquina virtual no miden la velocidad del OPPO.

#### Resultado del OPPO

El 27 de diciembre el OPPO llegó al entorno gráfico de WinPE. La fotografía
muestra el título de la aplicación, la ventana de consola vacía y el fondo
oscuro del panel en el centro de la pantalla. No se distinguen ni las letras
del panel ni la banda de prueba de la consola. Se alcanzó la fase posterior
a la prueba de celdas. El propietario comunicó que reinició por sí solo
y ADB confirmó el regreso a ColorOS.

El arranque demuestra que el perfil de 48 MHz, el piloto DMA, la comparación
del prefijo y el barrido de GRAIN pasaron sus comprobaciones. No hay una
lectura fiable del contador de KiB de Windows ni una foto de la velocidad
del WIM. Se dejan pendientes esas cifras. Que se vea el rectángulo del
panel permite investigar una presentación de texto mediante bloques,
independiente de las fuentes del sistema. No identifica la causa del fallo.

Fastboot confirmó la escritura del recovery original de F.72. ADB confirmó
el arranque completo de Android con batería al 100 %. Se repuso el WIM del
42 y se verificaron los 89 archivos activos y las copias anteriores. No se
leyó de vuelta la partición recovery en este ciclo.
[Resultados y límites del 43](../evidence/winpe-grain-dma-lab-43.json)

#### Del panel al escritorio

La [DSDT actual](../OppoReno5LitePkg/Library/OppoAcpiLib/OppoAcpiLib.c)
solo declara ocho procesadores `ACPI0007`. Carece de un nodo para MSDC1 y
de otro para el controlador USB. En el WIM están `sdbus.sys`, `sdport.sys`,
`sdstor.sys`, `USBXHCI.SYS`, `USBHUB3.SYS`, `hidusb.sys`, `kbdhid.sys` y
`kbdclass.sys`. Al [revisar las 692 rutas INF](../scripts/winpe/inventory.py), incluidas las de WinSxS, no
aparecieron referencias textuales a MT6779, CPH2205, MSDC ni MediaTek.
La revisión no demuestra compatibilidad ni descarta un controlador genérico.
No se debe presentar un identificador de otro controlador para forzar una
coincidencia.

Para validar un volumen de sistema persistente, primero hay que describir
el dispositivo real y sus recursos, asociar un controlador compatible y
demostrar una lectura independiente después del traspaso de UEFI. El
[modelo de identificación ACPI de Windows](https://learn.microsoft.com/en-us/windows-hardware/drivers/bringup/device-management-namespace-objects)
y el [orden de carga del controlador de arranque](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/specifying-driver-load-order)
definen dos comprobaciones distintas. El [inicio de WinPE en RAM](https://learn.microsoft.com/en-us/windows-hardware/manufacture/desktop/winpe-intro?view=windows-11)
permite probar gráficos y comandos sin que ese volumen esté disponible.

### WinPE ARM64 con panel de bloques (44)

Se conservó la imagen de recovery del [43](#winpe-arm64-con-grain-y-dma-43).
Por eso, antes del logotipo, EDK2 sigue identificando sus mediciones con
`PE43`. El cambio está en el WIM. El panel de Windows se identifica con
`OPPO / 44`. El mapa de RAM, la selección de reloj, el piloto y la lectura
del WIM tienen las mismas comprobaciones que en el 43.

[Panel44.h](../scripts/winpe/Panel44.h) dibuja cada trazo como un rectángulo
con `FillRect`, la misma operación que ya hacía visible el fondo. El panel
prescinde de la selección de fuentes y de `DrawText`. Cada segundo actualiza
la cuenta atrás y cada cinco vuelve a consultar los dispositivos Raw Input.
La RAM y las letras de unidad corresponden al momento en que se abre el
panel. La cifra grande trunca a MiB. La línea siguiente conserva los KiB.
`CELDAS OK` significa que se leyeron los caracteres y atributos escritos en
el búfer de consola. La visibilidad de esa fila se comprueba con una foto.

#### Preparación privada del 44

En Windows, con las rutas de salida y de las cabeceras de Visual C++ ya
definidas, compilar la variante ARM64 con LLVM y el SDK de Windows.

```powershell
.\scripts\winpe\build_probe.ps1 -Output $Bin -VcInclude $VcInclude -Pixels
```

En el entorno con Python y `wimlib-imagex`, indicar la carpeta `Media` del
42, el ejecutable generado y una carpeta de salida nueva.

```bash
python3 scripts/winpe/prepare.py "$MEDIA42" "$BIN/OppoPe44.exe" "$OUT44" --pixels
```

La herramienta rechaza el ejecutable del panel equivocado. La copia conserva
los 89 archivos del medio y cambia solo `sources/boot.wim`. Dentro del WIM
cambia `startnet.cmd` y se añade `OppoPe44.exe`. Se verifican las rutas,
los enlaces y los dos archivos extraídos de la copia. Omitir ambas opciones
de variante permite reproducir el 43.

#### Pruebas virtuales del 44

Dos arranques en EL1 directo del modelo CPH2205, con ocho Cortex-A76 o
bien ocho Cortex-A55 virtuales, llegaron al panel. Windows mostró
4 220 592 KiB en ambos, con páginas de 4096 bytes, `WPEINIT=0` y solo
`X:`. El modelo registró 692 transferencias DMA completas por arranque.
El reloj de QEMU no sirve para medir el rendimiento del lector físico.

En dos arranques aparte, con la placa virtual genérica y AAVMF, se probó
el panel sin teclado y con un teclado USB virtual. En el segundo, `V`
ejecutó de nuevo `ver`, la etiqueta cambió de `AUTO VER` a `V / VER` y
la cuenta volvió a 120 segundos. Los cuatro invitados terminaron al pedir
el reinicio. La prueba de la tecla solo corresponde a la máquina virtual.

Un tercer arranque en la placa genérica comprobó el prompt. Después de
`V`, se envió `F2` al teclado virtual. En `X:\Windows\System32` se
escribieron `echo pe44` y `ver`. La consola respondió con `pe44` y
`10.0.26100.1`. Se cerró el ensayo con `wpeutil reboot`.

En un cuarto arranque genérico se conectó además un segundo disco, una
imagen FAT16 de 32 MiB en solo lectura por `usb-storage`. Contenía un
archivo `PE44.TXT` con un código aleatorio ausente del WIM. El panel pasó
de `X:` a `C: X:`. Tras `F2`, `type C:\PE44.TXT` devolvió el código esperado.
El SHA-256 de la imagen fue idéntico antes y después. Este control comprueba
que el panel detecta otra unidad cuando la pila USB tiene un host compatible.

Para repetir el control de entrada con una imagen GPT de prueba y el WIM
privado del 44, usar QEMU AArch64 `virt` con GICv3 y ACPI, un Cortex-A76 con
`has_el2=off`, 4096 MiB de RAM, `ramfb` y AAVMF con una copia privada de las
variables. Conectar la imagen de arranque en solo lectura por
`virtio-blk-pci`. Comparar el arranque sin periféricos con otro que añada
`-device qemu-xhci -device usb-kbd`. En el panel, `F2` abre la consola
y cancela la cuenta atrás. El reinicio del invitado se puede solicitar con `wpeutil reboot`.

#### Resultado físico del 44

El CPH2205 completó el barrido GRAIN de 730 900 KiB y llegó a WinPE. En
el firmware se leyeron los primeros 16 MiB del WIM a **21 858 KiB/s**
(21,346 MiB/s), a 48 MHz y cuatro bits. La huella `F4643C435693D360`
coincide con el prefijo del WIM preparado en la PC. Se observaron 34
inicios, 34 finalizaciones y 34 guardas DMA, incluido el piloto. En el
modelo se registraron 33 en este punto. No se exige el mismo reparto
de lecturas entre dos disposiciones FAT diferentes.

El [recuento de UEFI](../OppoReno5LitePkg/Library/OppoMemoryPlanLib/OsMemoryMap.c)
dio **4 220 592 KiB** (4,025 GiB) de memoria general. Había 1 486 584 KiB
por debajo de la dirección de 4 GiB y 2 734 008 KiB a partir de ella.
`FREE` indicaba 4 204 636 KiB convencionales. El mensaje `ConvertPages` señala el intervalo
`0x10000000–0x10340fff`. Coincide con la base solicitada por `BOOTAA64.EFI`
y los `0x341000` bytes de su imagen. Esa base queda por debajo del inicio
de la RAM del OPPO en `0x40000000`. El [cargador de EDK2](https://github.com/tianocore/edk2/blob/b03a21a63e3bd001f52c527e5a57feddb53a690b/MdeModulePkg/Core/Dxe/Image/Image.c#L678-L711)
vuelve a intentarlo en una dirección disponible. Aquí `LoadImage` devolvió
`SUCCESS` y WinPE abrió su ventana. El mismo aviso aparece en el modelo que
sí muestra el texto.

El panel ocupó la posición y el tamaño esperados. Faltaron incluso las
líneas y la barra de tiempo. El título no permite transcribir con fiabilidad
la memoria física de Windows, las unidades o los dispositivos de entrada.
La [inspección del cuarto byte de cada píxel](DISPLAY_HANDOFF.md#por-qué-se-investiga-la-opacidad)
separa lo observado en la pantalla de la prueba de composición en QEMU.

El OPPO volvió solo a ColorOS. Fastboot confirmó la escritura del recovery
F.72 y ADB el arranque completo con batería al 100 %. Se repuso el WIM del
42 y se verificaron los 89 archivos del medio, incluidos el WIM y
`BOOTAA64.EFI`, y los respaldos anteriores. No se leyó de vuelta la
partición recovery. Se retiró la carpeta temporal vacía del 44.

#### Qué falta para una sesión interactiva

El [árbol de la placa](HARDWARE_VALIDATION.md#recursos-de-placa-que-condicionan-los-controladores)
describe un controlador xHCI y cambio de rol OTG. La prueba virtual usa
un xHCI emulado. En el teléfono falta verificar el rol host, la alimentación
del periférico y la enumeración de un teclado real. Para la microSD, la
primera evidencia útil después de salir de UEFI sería leer desde Windows
un archivo de referencia del medio físico y contrastar su contenido.
La lectura previa de EDK2 y la unidad de RAM `X:` no cubren esa prueba.

[Mediciones y límites del intento 44](../evidence/winpe-pixel-lab-44.json)

### WinPE ARM64 con mezcla constante (45)

Para comprobar por qué el [panel del 44](#winpe-arm64-con-panel-de-bloques-44)
y el contenido del terminal se veían negros, se mantuvo idéntico el WIM.
La [prueba de opacidad de GOP](DISPLAY_HANDOFF.md#mezcla-constante-del-plano-de-winpe-45)
conserva los perfiles de RAM y microSD. En el registro de EDK2, `GOP CTRL`
refleja el estado anterior al ajuste y `GOP OPAQUE` el resultado de este.
El temporizador, el contenido de `startnet.cmd`, la medida de memoria y la
verificación de celdas no se modificaron.

#### Lectura de la tarjeta en UEFI

GRAIN terminó correctamente. Se verificaron 616 488 KiB bajos y
114 412 KiB altos, con cero ocupados dentro del plan de 730 900 KiB.
El lector pasó a cuatro bits y 48 MHz. En el punto de control de los
primeros 16 MiB de `boot.wim` se observaron **21 841 KiB/s** (21,329 MiB/s).
El piloto se completó y los contadores de inicio, finalización y guardas DMA
marcaron 33. La huella `F4643C435693D360` coincide con la del intento 44.
`READ GATE=SUCCESS CMD 0 INT 00000000` precedió a `LoadImage` con éxito.
Estas cifras miden el lector de EDK2 antes de que Windows tome el control.

#### Resultado físico en WinPE

La [sonda de Windows](../scripts/winpe/Probe.c) mostró el panel y la línea
de control de la consola. La comparación usa los KiB de ambas pantallas
porque la cifra grande en MiB se presenta sin la parte fraccionaria.

| Lectura | Resultado en el CPH2205 |
| --- | --- |
| Memoria general en UEFI | 1 486 584 KiB bajos + 2 734 008 KiB altos = **4 220 592 KiB** |
| Memoria convencional de UEFI en ese instante | 4 204 636 KiB |
| `GlobalMemoryStatusEx` en Windows | **4 220 592 KiB** totales (4,025 GiB), 3 522 088 KiB disponibles |
| `GetSystemInfo` | Páginas de 4096 bytes, un procesador indicado |
| Inicio y consola | `WPEINIT=0`, `CELDAS OK`, `AUTO VER 10.0.26100.1` |
| Entrada y unidades | `TECLADOS 0`, `RAW 0`, solo `X:` |
| Cuenta atrás en la foto | 115 segundos restantes |

La diferencia entre el total de UEFI y el de Windows es **0 KiB**.
La memoria disponible de Windows cambia durante la ejecución. El total
no mide la capacidad instalada ni sustituye una prueba de toda la RAM.
La aplicación mostró una CPU en el teléfono y ocho en los dos arranques
virtuales. El [análisis de las CPU](ACPI.md#procesadores-observados-en-winpe-45)
distingue el recuento de Windows de la topología que describe el firmware.

La versión se obtuvo en modo automático. No se ha demostrado la recepción
de una tecla en este arranque. La única letra visible correspondía a la
unidad de RAM de WinPE. Sigue pendiente leer desde Windows un archivo de
la tarjeta física y verificar su contenido después de `ExitBootServices`.

#### Restauración del 45

El propietario confirmó la vuelta a ColorOS. Fastboot confirmó la escritura
del recovery F.72 y ADB verificó otro arranque completo de Android. Se
repuso `sources/boot.wim` del 42 y se verificaron los 89 archivos de la
microSD y los respaldos anteriores. Una segunda lectura confirmó los SHA-256
del WIM y de `BOOTAA64.EFI`. Se retiró el directorio vacío del intento.
La batería final fue del 100 %. El recovery se verificó por la respuesta
de Fastboot y el arranque posterior, sin releer la partición.

[Pruebas del intento 45](../evidence/winpe-opaque-lab-45.json)

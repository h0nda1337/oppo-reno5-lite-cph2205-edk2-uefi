# Windows 11 ARM64 en microSD y táctil FT3518 · prueba 48

## Alcance

En el [47](WINDOWS11-PORT.md#resultado-en-el-cph2205), el OPPO llegó a
«Un momento…» y seguía allí más de dos horas después. El 48 mantiene la
instalación privada de Windows 11 Pro ARM64 en la tarjeta, reduce la cantidad
de datos que necesita leer Windows y añade un dispositivo de entrada.
La prueba en el PC evalúa si se llega al selector de país de Windows en
el modelo del CPH2205 y si la lista responde a un deslizamiento.

El perfil es experimental. Las escrituras del invitado se guardan en RAM
y se pierden al reiniciar el equipo. El lector de almacenamiento utiliza
únicamente la interfaz externa de la microSD. El programa de prueba usa
el disco de 66 GiB del [46](WINDOWS11.md), con una actualización
independiente y ficheros de control. El repositorio excluye esos ficheros,
los paquetes firmados, las claves y las capturas de memoria.

## Resultado en el CPH2205

**En el OPPO, Windows 11 mostró «Un momento…» y después se detuvo
con `CRITICAL_PROCESS_DIED`.** El propietario avisó de la pantalla de
espera unos 15 minutos después del reinicio y de la pantalla azul hacia
el minuto 31. Son los tiempos de los avisos. Se desconoce el momento
exacto de cada cambio. El propietario transcribió el código de parada.

El [error 0xEF](https://learn.microsoft.com/en-us/windows-hardware/drivers/debugger/bug-check-0xef--critical-process-died)
indica que terminó un proceso o hilo crítico de Windows. El código por sí
solo no identifica al proceso ni la causa. No se recuperaron eventos ni
un volcado de Windows de este arranque. Los cambios del disco de prueba
estaban en RAM. Los eventos del asistente obtenidos en la máquina virtual
pertenecen a otras ejecuciones.

No se conservó la línea de la sonda de UEFI `W48 FT3518`. Se desconoce si
el firmware identificó el panel en este arranque. Tampoco se confirmó la
aparición del selector de país ni se pudo probar un gesto en él.

### Regreso a ColorOS

Se conservaron los 105 archivos anteriores al añadir cuatro en
`EFI/OPPO/W11LAB48`. La prueba usó la base del 46 y la actualización del
48. Se mantuvo aparte la carpeta del 47.

Tras el regreso a Android, Fastboot confirmó la escritura del recovery
original. Se verificó otro arranque de ColorOS F.72 por ADB. No se releyó
directamente la partición de recovery. La única partición escrita por
Fastboot fue `recovery`. La comprobación de la microSD tras la restauración
confirmó por SHA-256 los 89 archivos originales, los 14 del 46, los dos
del 47 y los cuatro del 48. En total, se verificaron 109 archivos.

### Qué medir en otra prueba

Para investigar el 0xEF conviene registrar qué proceso o hilo terminó y
el último error de Windows antes de la parada. La línea `W48 FT3518`
serviría para verificar la detección del panel en UEFI. Son dos mediciones
independientes.

En la VM se puede comparar la misma instalación con la entrada activada
y desactivada, manteniendo el lector y sus tiempos de respuesta. Si el
fallo se reproduce, esa comparación ayudaría a evaluar la influencia de
la entrada. La respuesta táctil del OPPO requiere un gesto en el teléfono.

## Resultado en el modelo del CPH2205

**Con el candidato 48, Windows 11 Pro ARM64 llegó al selector de país
en dos arranques independientes.** En ambos, el controlador de un dedo
permitió desplazar la lista hacia arriba y hacia abajo.

Las dos ejecuciones usaron el mismo firmware y los mismos archivos de
Windows 11 24H2, compilación 26100.4349 en español de México. Cada una
empezó con RAM nueva y el mismo disco de solo lectura. Windows utilizó
un procesador Cortex-A55 del modelo. La segunda ejecución introdujo
una demora de 180 a 460 µs por lectura CMD17 de Windows y 6 ms extra
cada 4096 lecturas. Estas demoras son sintéticas.

| Medición desde el inicio de la VM | Normal | Con demoras |
| --- | ---: | ---: |
| Selector estable | 33 min 54 s | 52 min 23 s |
| Primer gesto | 36 min 14 s | 54 min 35 s |
| Segundo gesto | 37 min 01 s | 55 min 40 s |
| Fin de la observación | 38 min 37 s | 57 min 38 s |
| Sectores leídos por el controlador al cierre | 3 264 006 | 3 346 750 |
| Páginas de 4 KiB para cambios en RAM al cierre | 117 432 | 121 088 |
| Errores del lector | 0 | 0 |

En ambas ejecuciones México aparecía seleccionado por defecto.
El primer gesto dejó Anguila arriba. El segundo devolvió México al inicio.
Las letras se desplazaron 388 píxeles hacia arriba y 388 hacia abajo.
El título y el botón «Sí» conservaron sus píxeles. Al final también se
veía el puntero. En cada ejecución hubo 50 muestras de contacto, dos
liberaciones, 52 informes HID, cuatro pasos de rueda por sentido y cero
clics. No se confirmó el país.

El evento de Shell 62403 registró `FirstWebAppVisible OobeRegion`
a los 1878 y 3007 segundos del reloj del invitado. Los eventos de
Plug and Play confirmaron la configuración y el arranque del lector,
el controlador del FT3518, el dispositivo virtual y la colección HID
de ratón. Ninguna de las dos ejecuciones registró la excepción de carga
del módulo de voz. Ambas registraron cierres de Explorer y ShellHost,
uno de cada proceso en la primera y dos en la segunda. Los tiempos de
la tabla se miden con el reloj del PC.

**Comparación con el 47.** En el arranque normal del 48 y en el
arranque satisfactorio del 47 se identificó el mismo fotograma completo
por SHA-256. El 47 llegó a él a los 46 min 35 s, con 5 822 214 sectores
leídos por el controlador de Windows. En el 48, las mediciones justo antes y
después de ese fotograma registraron entre 3 002 310 y 3 023 918 sectores,
un 48 % menos. El uso de páginas de 4 KiB para cambios en RAM pasó de
78 089 a un intervalo de 115 114 a 115 420. Son muestras de ejecuciones independientes.
Cambian también los controladores y la actividad de los servicios.
En la ejecución con demoras solo cambió parte del dibujo del globo y el
avión de papel en el fotograma inicial. El selector, el título y el botón
coincidieron con los de la ejecución normal. Los tiempos del modelo no
permiten predecir cuánto tardará el teléfono.

**Resultados adversos.** Dos ensayos previos con la colección de diez
contactos y el mismo lector de 4 KiB quedaron antes del selector. En
uno se registró otra excepción del módulo de voz. En el otro se vio
[`DRIVER_PNP_WATCHDOG`](https://learn.microsoft.com/en-us/windows-hardware/drivers/debugger/bug-check-0x1d5--driver-pnp-watchdog)
a los 12 min 01 s. No se identificó al controlador responsable.
La prueba del puntero no demuestra que se hayan eliminado estos fallos.

**Comprobaciones independientes.** Se compararon los 66 GiB del disco
virtual con su referencia y se leyeron de nuevo los 20 archivos de los
tres perfiles de Windows. La tarjeta virtual emplea 89 entradas de
relleno para aproximar el espacio libre. Su tabla de particiones es
sintética. No reproduce el orden de los archivos de la tarjeta física.

Una segunda compilación de EDK2 difirió solo en 26 registros de depuración
CodeView por las rutas y sus longitudes. Al recompilar los dos paquetes
de controladores coincidieron los archivos INF y todas las secciones de
los ejecutables con las versiones firmadas para el invitado. Se superaron
554 pruebas de Python y 24 casos de la placa con cada perfil de lectura.
Los [resultados resumidos](../evidence/windows-11-lab-48.json) separan
las pruebas de WinPE, los ensayos previos y los dos arranques del cliente.

## Qué falta comprobar en el teléfono

En la VM, la línea `W48 FT3518 STAGE 9 ID 5452 ACTIVE 1` confirmó que
el firmware identificó el panel simulado y habilitó su descripción ACPI.
Con `ACTIVE 0` el dispositivo queda oculto. El identificador por sí solo no
acredita que el controlador reciba contactos. La prueba física requiere ver
la lista de países en Windows y que un deslizamiento en el centro de
esa lista cambie las filas sin activar «Sí». Quedan pendientes esa
respuesta y la estabilidad de las lecturas del FT3518 en el teléfono.

## Diagnóstico del asistente

Los registros del PC proceden solo del disco de pruebas de cada VM.
Después de cerrar el emulador se comprobaron los sectores anotados por el
lector y se reconstruyó en otra copia la parte modificada de NTFS. Cada
lectura de eventos se limita al arranque en estudio.

| Perfil en el modelo | Último resultado observado | Evento de Shell |
| --- | --- | --- |
| 47, primera ejecución A55 | Espera al cerrar a los 62 min 29 s | Excepción de carga de `SpeechRecognition` |
| 47, repetición A55 | País visible a los 46 min 19 s | `FirstWebAppVisible OobeRegion` |
| 47, control con espera de servicios ampliada | Espera al cerrar a los 53 min 24 s | Excepción de carga de `SpeechRecognitionController` |

Los dos fallos incluyen `UnhandledException` del componente
`CloudExperienceHost`, evento 62403, al cargar un módulo opcional
`sample/CloudExperienceHostAPI.Speech`. La instalación que sí mostró el
país también registró cierres de Explorer y ShellHost y una dependencia
inicial de AppXSvc que falló. Esos avisos por sí solos no permiten
predecir el desenlace. No se obtuvieron estos registros del OPPO.

El control cambió solo la espera del administrador de servicios en una
copia de la VM. Se confirmó un evento 7009 con 180 000 ms. Ese valor
solo afecta al [arranque de servicios](https://learn.microsoft.com/en-us/troubleshoot/windows-client/system-management-components/windows-trace-session-manager-service-not-start-event-id-7000).
No corrige por sí solo la pantalla de espera. Se conservan el asistente y
los componentes originales de Windows. El ensayo termina antes de aceptar
un país, crear una cuenta o introducir datos.

## De los pines al contacto de Windows

**Evidencia del modelo físico.** La descripción F.72 del CPH2205 contiene
`/soc/i2c0@11007000/Focaltech@38`, FT3518, 4320 × 9600 unidades y pantalla
de 1080 × 2400. El perfil de entrada en ColorOS tiene diez ranuras,
X de 0 a 4319 e Y de 0 a 9599. La captura de esas capacidades excluye
las coordenadas de uso del propietario.

[BloodRose en el teléfono](https://github.com/h0nda1337/bloodrose-cph2205/blob/92728b06204bc1a76f4c67c24c3d0dfea16c8fb9/docs/phone-2026-12-21.md)
documenta el desplazamiento de una lista en ambos sentidos en el perfil
31c. Su [referencia del FT3518](https://github.com/h0nda1337/bloodrose-cph2205/blob/92728b06204bc1a76f4c67c24c3d0dfea16c8fb9/diagnostics/bringup-2026-12-21/kernel-reference/cph2205-ft3518-touch-08/ft3518_touch.c)
y el [transporte I²C del MT6779](https://github.com/h0nda1337/bloodrose-cph2205/blob/92728b06204bc1a76f4c67c24c3d0dfea16c8fb9/kernel/patches/0010-mt6779-native-i2c-transport.patch)
sirvieron para contrastar la secuencia eléctrica, los dos registros de
identificación, la escala y los informes vacíos. Las implementaciones
de UEFI, KMDF y la placa virtual se escribieron para este proyecto.

| Recurso | Comprobación y acción del 48 |
| --- | --- |
| Reloj | Comprueba la selección retenida en `0x100000B0` y solo usa la compuerta de I²C0, grupo 0, bit 11. |
| Patillas | Admite GPIO o I²C0 en 51 y 52. Exige modo GPIO para 4 y 58. Usa los registros SET/CLR de dirección y salida de estos dos pines. |
| FT3518 | Mantiene el reinicio en bajo 1 ms, activa GPIO4, espera 10 ms, libera GPIO58 y espera 200 ms. Lee `A3 → 54` y `9F → 52` en la dirección de siete bits `0x38`. |
| Interfaz de Windows | La DSDT incluye `SD48` con `OELB0148` para MSDC1 y `TP48` con `OELB0048` para la página de I²C0 en `0x11007000`. El estado de TP48 pasa de 0 a 15 solo tras validar el panel. |

Las direcciones y las máscaras se comprobaron con el árbol del teléfono y
las fuentes del fabricante para [reloj](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/0e1e01b9fb281b02d1f50f12ea475d881f3fafd5/drivers/clk/mediatek/clk-mt6779.c#L1323-L1327),
[compuerta I²C0](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/0e1e01b9fb281b02d1f50f12ea475d881f3fafd5/drivers/clk/mediatek/clk-mt6779.c#L1397-L1398),
[GPIO](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/0e1e01b9fb281b02d1f50f12ea475d881f3fafd5/drivers/pinctrl/mediatek/pinctrl-mt6779.c#L27-L78)
y [acceso I²C](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/0e1e01b9fb281b02d1f50f12ea475d881f3fafd5/drivers/i2c/busses/i2c-mtk.c#L1028-L1037).

La [sonda de UEFI](../OppoReno5LitePkg/Drivers/OppoBdsDxe/TouchBoot.h)
conserva los campos que cambia. Si se rechaza el panel intenta restaurarlos
y deja el dispositivo táctil oculto. Si no puede verificar la restauración
durante la sonda, se detiene el arranque. El éxito deja el bus preparado
para Windows. El perfil táctil no reprograma el PMIC, el origen del reloj,
el enrutamiento de interrupciones ni el firmware del panel.

**Lectura de los contactos.** La misma [rutina de FIFO](../OppoReno5LitePkg/Include/OppoFtFifo.h)
consume hasta ocho bytes por transacción con inicio repetido. Un informe
empieza con 15 bytes desde `0x01`. Según el formato se lee el final en
`0x3E` o la continuación de 47 bytes desde `0x10`. No se usa DMA para
el táctil. Hay que comprobar en el panel real si la trama se mantiene
estable entre lecturas cortas. La simulación conserva los datos de la trama.

El [controlador ARM64](../scripts/windows-touch/oetp.c) consulta desde un
temporizador KMDF de una sola ejecución a nivel pasivo, con intervalo
nominal de 16 ms. El intervalo depende de la planificación del sistema.
Un fallo de transporte detiene el sondeo. El [decodificador](../scripts/windows-touch/TouchWire.h)
comprueba identificadores, límites, tamaño y número de contactos. Conserva
la última posición al levantar el dedo. Desde la revisión `0.48.0.2` tolera
una o dos consultas vacías durante un arrastre. La tercera suelta el contacto.
Una liberación explícita se transmite de inmediato.

En la revisión `0.48.0.3`, el marcador `FF FF FF` requiere además leer
el registro final y volver a comprobar la identidad del chip al empezar
cada ráfaga y al cumplirse dos segundos si persiste. La primera lectura
de ese patrón en [BloodRose](https://github.com/h0nda1337/bloodrose-cph2205/blob/92728b06204bc1a76f4c67c24c3d0dfea16c8fb9/diagnostics/bringup-2026-12-21/kernel-reference/cph2205-ft3518-touch-08/ft3518_touch.c#L670-L697)
podía aparecer en medio de un arrastre. En una prueba del controlador
en el PC, al introducir uno y luego dos marcadores en el segundo de dos
gestos, la revisión anterior emitió cuatro finales de contacto. La nueva
emite dos. Un fallo de identidad o de comunicación detiene el sondeo.

La entrada se entrega a Windows mediante [VHF](https://learn.microsoft.com/en-us/windows-hardware/drivers/hid/virtual-hid-framework--vhf-).
El [descriptor HID](../scripts/windows-touch/TouchDescriptor.h) declara una
[pantalla táctil](https://learn.microsoft.com/en-us/windows-hardware/design/component-guidelines/touchscreen-required-hid-top-level-collections)
con diez contactos, informe paralelo de 64 bytes y respuesta de dos bytes
para el máximo de contactos. Se registran contadores agregados en la VM.
No se conserva una lista de posiciones.

### Dos maneras de entregar la entrada

El descriptor anterior se conserva como perfil de pantalla táctil. En un
primer arranque de Windows 11 en la VM, el controlador, VHF y la colección
táctil arrancaron. Llegaron 52 informes de dos trazos. El contenido de la
lista siguió idéntico. En otra prueba, una aplicación de diagnóstico propia
en WinPE obtuvo el máximo de diez contactos y leyó bien los ejes del
descriptor. Windows seguía sin ofrecer un digitalizador utilizable. La
[asociación entre panel y pantalla](https://learn.microsoft.com/en-us/windows-hardware/design/component-guidelines/digitizer-display-mapping)
queda por investigar. Esas pruebas no identifican una causa única.

El [perfil de un dedo](../scripts/windows-touch/TouchPointer.h), revisión
`0.48.0.7`, usa el mismo lector y presenta a Windows un ratón HID absoluto.
La posición se escala de 0 a 32 767 en cada eje. Un desplazamiento vertical
de al menos 100 píxeles desde el último paso produce un paso de rueda.
Al subir el dedo se ven los elementos siguientes de la lista. Este perfil
no ofrece pellizcos, escritura a mano, arrastre con botón ni multitáctil.

La pulsación requiere un contacto inicial explícito, otra muestra del
mismo dedo y un informe de liberación de ese identificador entre 25 y
750 ms después. El movimiento máximo es de 18 píxeles por eje. Si aparece
otro dedo, un marcador FF o una trama inválida se cancela el clic. Perder
el contacto por tiempo agotado tampoco equivale a pulsar. El código
solo emite un botón al finalizar una secuencia válida.

Con el binario de un dedo, la ventana de prueba de WinPE registró en
el PC el recorrido de (440, 1652) a (440, 1220) y la vuelta al origen.
Recibió cuatro pasos de rueda por sentido y ningún clic.

En una segunda VM de WinPE, una placa de prueba privada generó seis
muestras en la misma posición y una liberación explícita en el centro de
una ventana vacía. La aplicación registró un botón pulsado y soltado.
Al repetir en otra posición con una lectura FF intercalada, la posición
cambió y los dos contadores de botón siguieron en uno. En las dos pruebas
se verificó que el controlador de la imagen coincide byte a byte con el
que va en Windows 11. El experimento de clic se limita a WinPE. La placa
pública solo simula desplazamientos cuando el operador los solicita.

## Lecturas pequeñas en el controlador de Windows

El cargador de UEFI conserva las páginas de 64 KiB. En Windows,
`oesd48.sys` lee porciones de 4 KiB y conserva una caché de 8 MiB. El
formato de la base sigue siendo el del 46. Los archivos de la prueba 47
pueden coexistir en otra carpeta. El 48 usa directamente `W11LAB46`
y `W11LAB48`.

La [tabla de comprobación](../scripts/pack_windows_blocks.py) contiene
dieciséis CRC-32 por página almacenada, primero para la base y luego
para la actualización, en orden físico de empaquetado. Antes de leer
una porción que falta en caché, [el lector](../OppoReno5LitePkg/Drivers/OppoBdsDxe/WindowsBlocks.h)
recompone el CRC de los 64 KiB a partir de esos dieciséis valores y lo
compara con la entrada del índice. También comprueba los datos de los
4 KiB recibidos. Un fallo invalida la operación. Los CRC detectan daños
accidentales. Los manifiestos SHA-256 privados permiten comparar archivos
antes y después de la copia.

### Mediciones con datos sintéticos

Se eligieron 255 páginas almacenadas distintas en la misma imagen lógica.
Se vaciaron las etiquetas de la caché al empezar cada serie. Se comparó
cada lectura con el contenido de referencia y se repitió inmediatamente
para comprobar el acierto en caché.

| Operación | Sectores de 512 bytes en el 47 | Sectores de 512 bytes en el 48 |
| --- | ---: | ---: |
| 255 lecturas de 4 KiB en frío | 32 640 | 2 040 |
| 255 lecturas de 64 KiB en frío | 32 640 | 32 640 |
| Repeticiones inmediatas | 0 | 0 |

El recuento excluye el montaje y los metadatos iniciales. Leer la tabla
tiene un coste fijo en memoria y accesos de inicio, dependiente de la
imagen y de la geometría FAT. La reducción de la primera fila se aplica
a ese patrón concreto. No mide el tiempo de inicio del OPPO.

## Cómo reproducir las comprobaciones en un PC

Usar las [dependencias del laboratorio](WINDOWS11-PORT.md) en un volumen
con archivos dispersos. El código no distribuye Windows, el WDK, EDK2 o
QEMU. Mantener los archivos de trabajo fuera del árbol público.

```bash
export EDK2_HEADERS="$EDK2_SOURCE"
python3 -B -m unittest discover -s scripts -p 'test_*.py'
bash scripts/test_touch_profile.sh
bash scripts/test_touch_aml.sh
bash scripts/test_windows_touch.sh
bash scripts/test_windows_blocks.sh

NATIVE_SD_BOOT_LAB=1 NATIVE_SD_POWER_LAB=1 NATIVE_SD_FAST_READ_LAB=1 \
NATIVE_EXTRA_MEMORY_LAB=1 NATIVE_SD_ACPI_BOOT_LAB=1 NATIVE_OS_RAM_LAB=1 \
NATIVE_WINDOWS_LAB=3 bash scripts/build_native_firmware.sh
FD=.build/native/sd-windows-touch-lab/OPPONATIVE.fd
python3 -B scripts/build_ram_machine.py "$QEMU_ARCHIVE" "$PRIVATE_BUILD" --windows-touch
python3 -B scripts/run_windows_lab.py "$QEMU48" "$FD" --jobs 1
```

`QEMU48` es la ruta al ejecutable producido por el paso anterior. La
variante `--windows-touch-delay` añade demoras sintéticas en CMD17 tras
la fase DMA. `run_windows_lab.py` utiliza el cargador pequeño del proyecto
con patrones conocidos. Es una prueba de la placa, del mapa de sectores
y del manejo de errores. El siguiente ensayo requiere el sistema completo.

Con un WDK para ARM64 y las herramientas LLVM en el PC, los dos comandos
siguientes compilan paquetes sin firmar. No instalan nada en el anfitrión.

```powershell
python -B scripts/windows-port/build.py --kit $Kit --output $DiskOut --sliced --offline-prep
python -B scripts/windows-touch/build.py --kit $Kit --output $TouchOut --pointer
```

El segundo comando selecciona la interfaz de un dedo. Sin `--pointer` se
compila la colección de diez contactos. Probar cada variante en un medio
independiente. Ambas reclaman el mismo dispositivo ACPI.

El primer comando conserva el registro de sectores del ensayo en RAM.
La opción `--offline-prep` permite reconstruir los cambios de la **VM**
para diagnóstico. Omitirla produce otro binario que se debe evaluar por
separado. El análisis de los contadores y el diario privado se hizo
por separado en el modelo de laboratorio. El teléfono no envía un diario al PC.

Se parte de una copia privada del disco virtual del 47, con ambos
controladores de prueba incorporados mediante el procedimiento de
[preparación sin conexión](WINDOWS11-PORT.md). `CLIENT_RAW` debe ser un
archivo GPT ordinario de 66 GiB. `BASE` y `BASE_JSON` corresponden al 46.
Elegir rutas nuevas para la actualización y los resultados. Guardar
los manifiestos fuera de las carpetas de datos. La última orden
comprueba el manifiesto nuevo antes de crear una tarjeta temporal.

```bash
python3 -B scripts/pack_windows_sd.py --check "$BASE_JSON" "$BASE"
python3 -B scripts/pack_windows_update.py "$CLIENT_RAW" "$BASE" "$UPDATE48" \
  --max-mib 12000 > "$INDEX_JSON"
python3 -B scripts/pack_windows_update.py --check "$INDEX_JSON" "$BASE" "$UPDATE48"
python3 -B scripts/pack_windows_blocks.py "$BASE" "$UPDATE48" > "$UPDATE48_JSON"
python3 -B scripts/pack_windows_blocks.py --check "$BASE" "$UPDATE48"
python3 -B scripts/run_windows_client.py --touch --cpus a55 \
  --program "$QEMU48" --native "$FD" --base "$BASE" --base-receipt "$BASE_JSON" \
  --update "$UPDATE48" --update-receipt "$UPDATE48_JSON" --output "$PRIVATE_RESULT"
```

### Comprobar la respuesta táctil

El observador público solo arma un gesto cuando su operador lo pide
en la VM. Se debe revisar el fotograma actual y comprobar que la lista
está abierta y que el tramo vertical de x = 440, y = 1652 a 1220 permanece
dentro de la lista. El gesto se produce en el modelo FT3518 por I²C.
QEMU no agrega periféricos USB ni un ratón independiente. En el perfil
de un dedo, el propio controlador de Windows convierte las lecturas
del FT3518 en informes de ratón.

1. Ya visible el país, crear el archivo vacío `touch-scroll` en
   `$PRIVATE_RESULT/a55` y comprobar visualmente el cambio de filas.
2. Con la lista aún visible, crear allí `touch-return` para la dirección
   opuesta. No seleccionar el país. El emulador limita la prueba a dos gestos.
3. Crear en ese directorio `stop-host-vm` para terminar la observación.
   Revisar `firmware.txt`, `board.log`, los fotogramas y `summary.json`.

Cada trazo de la placa genera 25 muestras de contacto. Durante el segundo
trazo, la placa intercala tres marcadores en dos grupos. Los contadores
de la placa miden lo que emitió el modelo. Para demostrar que Windows
lo procesó se necesita comparar la pantalla antes y después de cada gesto.
El [comparador](../scripts/check_windows_touch.py) usa tres capturas
RGB originales de 1080 × 2400 con el diseño de esta versión en español.
Elegir una imagen estable antes del desplazamiento, otra al terminar el
primer gesto y otra después del segundo. Con Pillow instalado en el PC,
ejecutar en orden las tres capturas.

```bash
python3 -B scripts/check_windows_touch.py "$ANTES" "$TRAS_SUBIR" "$TRAS_BAJAR"
```

Comprueba que el título y el botón conserven sus píxeles y que la fila
seleccionada salga de la vista. Compara los trazos de las letras a distintas
alturas. Si no encuentra suficientes letras comunes, exige que las filas
cambien y que se recupere exactamente la imagen inicial de la lista.
Los tiempos y la lectura de los eventos del invitado se revisan aparte.
En el teléfono la comprobación depende de un gesto real del propietario.

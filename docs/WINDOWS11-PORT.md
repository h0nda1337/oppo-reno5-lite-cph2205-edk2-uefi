# Windows 11 ARM64 tras la salida de UEFI · laboratorio 47

El [46](WINDOWS11.md#resultado-en-el-cph2205) se detuvo en
`INACCESSIBLE BOOT DEVICE` en el teléfono y en las dos simulaciones de
la placa. EDK2 leyó la tarjeta y cargó el gestor de Microsoft. Al tomar
el control, el kernel necesitaba volver a encontrar la partición NTFS
dentro del mismo disco GPT. El 47 implementa esa segunda lectura.

El [ensayo 48](WINDOWS11-TOUCH.md#resultado-en-el-cph2205) conservó
los archivos del 47 en una carpeta independiente. En dos arranques de
la VM se pudo desplazar la lista de países. El OPPO mostró la espera y
después `CRITICAL_PROCESS_DIED`. La causa sigue abierta.

El objetivo de la prueba en PC es llegar a una página
interactiva de la configuración inicial de Windows 11 Pro ARM64 en el
modelo del CPH2205. Se documentan por separado la máquina virtual,
el arranque físico, la entrada de usuario y la persistencia. Es una
prueba con un disco desechable. Los cambios realizados dentro del
Windows de prueba se pierden al reiniciar.

## Resultado en el CPH2205

El 28 de diciembre de 2026 el propietario vio **«Un momento…»** en el
OPPO. Es un avance sobre el error de volumen del 46. La última observación
seguía en esa pantalla. No se confirmó la lista de países, la entrada ni
el escritorio en el teléfono.

| Tiempo desde el reinicio | Observación |
| --- | --- |
| Inicio | Fastboot confirmó el reinicio con el recovery temporal |
| 17 min 21 s | El propietario informó de «Un momento…» |
| 1 h 00 min 24 s | Continuaban los puntos en movimiento |
| 2 h 33 min 52 s | El propietario volvió y comunicó la misma pantalla |

Son tiempos aproximados de los mensajes, sin observación continua.
Entre el primer y el último aviso de la pantalla de espera pasaron
2 h 16 min 31 s. La animación por sí sola no acredita que haya avanzado
la configuración. Las escrituras de Windows quedaron en RAM y se
perdieron al reiniciar. No se recuperaron registros del asistente físico.
Los errores de servicios medidos en la VM son pistas para el siguiente
ensayo. La causa de la espera en el OPPO sigue abierta.

Solo se usó la partición `recovery` para el firmware temporal y su
restauración. Fastboot confirmó la escritura de la imagen original y se
comprobó el arranque de ColorOS F.72 por ADB. No hubo relectura directa
de la partición. Se conservaron los dos conjuntos de Windows. Después
de volver a Android se verificaron por SHA-256 los 89 archivos iniciales,
los 14 del 46 y los dos del 47. La comprobación respalda la conservación
de los datos en la tarjeta. La medición de velocidad y la lectura de un
archivo de control desde una aplicación de Windows siguen pendientes.

## Qué ve cada sistema

| Momento | Lector | Operaciones sobre la microSD |
| --- | --- | --- |
| Antes de arrancar | EDK2 | Valida FAT32, índices y piloto. Lee por PIO y DMA de recepción |
| Salida de los servicios de arranque | EDK2 | Verifica que DMA esté detenida y cierra ambas interfaces de bloques |
| Arranque del kernel | `oelab.sys` | Comprueba el controlador, lee por PIO y construye su propio mapa del disco |
| Windows en ejecución | Storport y `oelab.sys` | Lee la tarjeta y conserva en RAM los sectores escritos por Windows |

El perfil `NATIVE_WINDOWS_LAB=2` añade un dispositivo estático
[`SD47`](../OppoReno5LitePkg/Include/OppoSdBootAml.h) bajo `\_SB` en la DSDT.
Su identificador `OELB0047` pertenece al experimento. La región de 64 KiB
desde `0x11240000` coincide con el [perfil del lector externo de esta
placa](../OppoReno5LitePkg/Library/OppoHandoffLib/SdProfile.c).
El nodo carece de métodos, interrupciones y canales DMA.
La versión del firmware se reconoce por el prefijo `W47` en la pantalla.
Los perfiles anteriores conservan la DSDT de procesadores.

El [miniport](../scripts/windows-port/oelab.c) usa el modelo de
[adaptador virtual de Storport](https://learn.microsoft.com/en-us/windows-hardware/drivers/storage/initialization-of-storage-virtual-miniport-drivers).
Requiere un recurso de memoria traducido con dirección y tamaño exactos.
El [lector de Windows](../scripts/windows-port/Pio.h) comprueba la
configuración heredada de MSDC1, el estado de DMA, el ancho del bus,
la FIFO y las interrupciones. El único comando que emite a la tarjeta es
`CMD17` para leer un sector. Los plazos de espera son acotados.
Un error de transporte detiene la sesión.

El controlador necesita que el firmware haya seleccionado la tarjeta y
mantenido la alimentación, el reloj y las patillas. Solo se ha diseñado
para este montaje de laboratorio con tarjeta de 60 456 960 sectores. No
admite extracción en caliente, suspensión ni un cambio de tarjeta.
El [código de la cola](../scripts/windows-port/Queue.h) copia los datos
en curso a un búfer privado y suelta el bloqueo antes de sondear el
lector. Si Storport cancela la solicitud, el trabajador descarta el
resultado. El estado de un disco con una escritura interrumpida deja de
ser fiable y el controlador impide más operaciones.

## Dos carpetas para un único disco

La carpeta original `EFI/OPPO/W11LAB46` conserva el índice y sus trece
partes. `EFI/OPPO/W11LAB47` aporta una actualización independiente.
Ambas usan páginas de 64 KiB y archivos de hasta 1 GiB. El límite conjunto
de datos es de 28 GiB. El disco presentado a Windows sigue midiendo
66 GiB lógicos y usa los [mismos sectores de partición](WINDOWS11.md#dos-sistemas-de-archivos-y-un-límite).

* El segundo `INDEX.BIN` identifica el formato `W11SD047`, versión 2.
  Incluye el número de páginas almacenadas por el padre y el CRC de su
  tabla. El CRC de los primeros 44 bytes protege la cabecera.
* Los primeros 16 MiB se guardan completos en la actualización. El piloto
  del firmware compara las lecturas PIO y DMA de esos datos.
* Una entrada ausente hereda la página original. Una página explícita de
  ceros elimina los datos anteriores en esa región del disco virtual.
* El [lector común](../OppoReno5LitePkg/Drivers/OppoBdsDxe/WindowsDisk.c)
  valida las cadenas de clústeres de ambas carpetas, los límites,
  el orden de los ordinales y la integridad de cada página cargada.
  El CRC permite detectar errores de lectura. Para identificar la copia
  preparada se contrastan los archivos con los SHA-256 guardados en el PC.

El [volumen de Windows](../scripts/windows-port/Volume.h) conserva el
contenido modificado por sectores de 512 bytes. El límite para las páginas
de datos es 1 GiB de RAM. Las tablas y búferes consumen memoria adicional.
El controlador reserva todas las páginas necesarias para cada solicitud
antes de copiar datos. Si falta espacio, devuelve un error de escritura.
Incluso un vaciado satisfactorio solo alcanza el disco en memoria.
El almacenamiento interno de Android queda fuera del mapa del miniport.

Durante la preparación en el emulador se puede compilar con
`OPPO_OFFLINE_PREP`. Cada página de RAM contiene entonces siete sectores
de datos y un registro de ubicación y CRC. El PC puede recuperar esos
sectores de la memoria de su propia VM al cerrarse, comprobarlos y
reproducirlos en una imagen hija nueva. Es una operación del laboratorio
de PC. El controlador carece de un exportador hacia la tarjeta. La
compilación ordinaria usa ocho sectores por página. El binario de preparación
tiene capacidad para **896 MiB de datos de sectores** dentro de 1 GiB de
páginas. Si los sectores escritos están muy dispersos, las páginas pueden
agotarse antes de llegar a ese máximo.

### Comprobaciones de la ruta de lectura

En una tarjeta de laboratorio, el miniport busca la firma del MBR y una
única entrada FAT32 válida de tipo `0x0B` o `0x0C`. Comprueba el inicio,
el tamaño, el sector de arranque y las cadenas de directorio. Durante
la [prueba física del 46](WINDOWS11.md#resultado-en-el-cph2205) el firmware
pudo leer los archivos de FAT32 mediante la partición que encontró EDK2.
El tipo de entrada en el MBR de la tarjeta real sigue sin comprobarse.

En el PC se compararon lecturas con clústeres de 4, 8, 16, 32 y 64 KiB y se
rechazaron seis MBR dañados o ambiguos. Para comprobar el estado volátil
se escribieron intervalos solapados y se volvió a abrir el mismo medio en
frío. Las pruebas incluyen el agotamiento de la reserva, fallos de lectura,
la cancelación de solicitudes y el final de la cola durante el apagado.

El [ensayo del FIFO](../scripts/windows-port/test_pio.c) comprobó 576
combinaciones de estados y tamaños de lectura. En 256 transferencias más
varió el número de bytes disponibles, intercaló esperas entre extracciones
y señaló el fin antes o después de la última palabra. Las 256 devolvieron
el sector esperado sin salirse del búfer. Cuando el FIFO se mantuvo vacío
durante los 100 000 sondeos, los 64 casos terminaron con error y el destino
intacto. Estas pruebas miden sondeos de un modelo de registros en el PC.

### Ensayo con latencia

La opción `--windows-delay` de [build_ram_machine.py](../scripts/build_ram_machine.py)
produce un segundo QEMU para el PC. El [modelo de prueba](../scripts/qemu-hardware/native-ram/sd-windows-delay.patch)
observa las siete lecturas de registros de `checkHandoff` y la solicitud
del sector cero después del piloto. Una solicitud del sector cero por
sí sola también puede proceder de UEFI. El analizador rechaza una serie
en la que se inicie otra DMA después de empezar a medir.

Para cada `CMD17` medido, la FIFO permanece vacía durante un plazo de
180 a 460 µs en pasos de 40 µs. Cada 4096 lecturas se suman 6000 µs. Son
retardos artificiales. La duración del arranque en el OPPO y el tiempo de
respuesta de la tarjeta real siguen sin medirse. El informe `SD-DELAY`
indica el número de DMA previas, las lecturas, las pausas largas, la suma
de retardos programados y las consultas que vieron la FIFO vacía.
El emulador conserva el mismo tamaño de tarjeta y devuelve los mismos
datos. El firmware, el controlador y Windows permanecen sin cambios.

## Qué significa el aviso de 1800 segundos

El [temporizador de BDS](../OppoReno5LitePkg/Drivers/OppoBdsDxe/OppoBdsDxe.c)
y las comprobaciones del contador están activos en el firmware.
[UEFI desactiva los temporizadores al salir de los servicios de arranque](https://uefi.org/specs/UEFI/2.10/07_Services_Boot_Services.html).
Si Windows queda detenido, el aviso inicial de 1800 segundos no garantiza
que el teléfono vuelva a ColorOS. El 46 requirió intervención manual.

## Repetición en PC

Las pruebas del lector y de la plataforma pueden repetirse con datos
sintéticos. Se usan las [dependencias del 46](WINDOWS11.md#cómo-repetir-las-pruebas-en-el-pc),
ACPICA, GCC, las herramientas de compilación AArch64, FAT y Python 3
con Pillow. Tanto el directorio temporal como el de compilación deben
admitir archivos dispersos grandes. El ejecutable de QEMU corresponde a
la variante `--windows` del proyecto.

```bash
export EDK2_HEADERS="$EDK2_SOURCE"
python3 -B -m unittest discover -s scripts -p 'test_*.py'
bash scripts/test_acpi.sh
bash scripts/test_acpi_install.sh
bash scripts/test_sd_boot_aml.sh
bash scripts/test_windows_disk.sh
bash scripts/test_windows_disk.sh --paired
bash scripts/test_windows_port.sh

NATIVE_SD_BOOT_LAB=1 NATIVE_SD_POWER_LAB=1 NATIVE_SD_FAST_READ_LAB=1 \
NATIVE_EXTRA_MEMORY_LAB=1 NATIVE_SD_ACPI_BOOT_LAB=1 NATIVE_OS_RAM_LAB=1 \
NATIVE_WINDOWS_LAB=2 bash scripts/build_native_firmware.sh
FD=.build/native/sd-windows-port-lab/OPPONATIVE.fd
python3 -B scripts/run_windows_lab.py "$QEMU" "$FD" --jobs 3
```

La última orden usa el pequeño [cargador de prueba](../scripts/qemu-hardware/windows-loader.c).
La prueba positiva compara patrones a ambos lados del límite de 64 GiB
y solicita el reinicio. En las 18 pruebas negativas el firmware debe
rechazar la tarjeta o la imagen antes de cargar el programa. La prueba de
ACPI repara la suma de verificación después de alterar cada uno de los
64 bytes del dispositivo, uno por ejecución. Esto comprueba la validación
del contenido además de la suma.

En Windows se compila el miniport con `clang-cl`, `lld-link` y el SDK y
WDK 10.0.26100.0 con bibliotecas para ARM64. El siguiente comando solo
genera el controlador sin firmar y su INF en un directorio privado nuevo.

```powershell
python -B scripts/windows-port/build.py --kit $Kit --output $DestinoPrivado
```

La compilación con `--offline-prep` añade los registros para el PC.
Para preparar la copia de Windows de laboratorio se usó un catálogo y
un controlador con firma de prueba. Se agregó el paquete a una imagen
sin conexión mediante [DISM](https://learn.microsoft.com/en-us/windows-hardware/manufacture/desktop/dism-driver-servicing-command-line-options-s14?view=windows-11)
en una VM auxiliar. La [carga de código con firma de prueba](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/the-testsigning-boot-configuration-option)
se habilitó exclusivamente en el BCD de esa imagen desechable. Esta
configuración se destina a pruebas aisladas, sin datos personales ni
conectividad de red. Mantener separados el BCD de la máquina anfitriona,
las claves del laboratorio y el paquete de distribución.

Para comparar una imagen privada ya preparada con el disco original,
el empaquetador acepta la imagen GPT sin comprimir. Los ejemplos usan
`BASE` para referirse al directorio original `W11LAB46` y `UPDATE` al
nuevo `W11LAB47`. Los dos manifiestos se guardan aparte. El primer
comando comprueba los archivos originales con su manifiesto de confianza.

```bash
python3 -B scripts/pack_windows_sd.py --check "$BASE_JSON" "$BASE"
python3 -B scripts/pack_windows_update.py "$CLIENT_RAW" "$BASE" "$UPDATE" \
  --max-mib 12000 > "$UPDATE_JSON"
python3 -B scripts/pack_windows_update.py --check "$UPDATE_JSON" "$BASE" "$UPDATE"
```

Para comparar los **66 GiB lógicos completos**, con los huecos y los
datos de ambas carpetas, se puede usar el comparador compilado por
`test_windows_port.sh`. Consume una imagen de tarjeta regular de
60 456 960 sectores y el disco de referencia, ambos en el PC. El lector
común reconstruye los bloques en orden, con verificación de CRC. Se
compara cada byte con la referencia. La prueba sintética incluye la
alteración de un bit de la referencia, un enlace simbólico y longitudes
incorrectas. Los dispositivos de bloques quedan excluidos.

```bash
.build/windows-port/compare "$CARD_FAT_IMAGE" "$CLIENT_RAW"
```

Para observar el arranque de un sistema privado se necesita espacio para
otra copia de ambas carpetas en una FAT32 temporal. El programa valida los
SHA-256 en esa tarjeta antes y después de la prueba. Usa la máquina del
proyecto, sus tablas, el lector de la placa, una sola ruta para los datos
y un directorio de salida nuevo fuera del repositorio.

```bash
python3 -B scripts/run_windows_client.py --program "$QEMU" --native "$FD" \
  --base "$BASE" --base-receipt "$BASE_JSON" \
  --update "$UPDATE" --update-receipt "$UPDATE_JSON" \
  --output "$PRIVATE_RESULT" --cpus a55 a76 --seconds 10800
```

El observador guarda el mensaje del firmware, los registros del modelo
y fotogramas distintos. Es posible cerrar solo el invitado actual creando
`stop-host-vm` en su directorio de resultados. El código de salida indica
si se alcanzó la llamada al cargador y se pudo cerrar QEMU. Hay que
inspeccionar los fotogramas para determinar el resultado de Windows.
El observador público se limita a los píxeles de la pantalla y a los
registros de la plataforma. El guardado de sectores durante la preparación
del sistema se realiza aparte en una VM privada.

### Segunda disposición de FAT32

Para ensayar una tarjeta distinta con **los mismos archivos**, se puede
añadir `--alternate-layout` al comando del observador y elegir otra salida.
La disposición normal emplea una partición `0x0C` en el sector 2048 con
clústeres de 32 KiB. La alternativa usa `0x0B`, sector 8192 y 16 KiB. La
opción se aplica exclusivamente a la imagen temporal del PC. El campo
`verified_after` de `summary.json` solo cambia a `true` una vez verificados
los tamaños y los SHA-256 leídos a través de FAT32 al terminar la ejecución.

## Qué logró el cliente de Windows en la VM

Las pruebas usaron Windows 11 Pro 24H2 ARM64, compilación 26100.4349,
en español de México. Windows recibió 4 220 592 KiB en el mapa EFI del
modelo y arrancó con un procesador. El perfil Cortex-A55 corresponde al
tipo del primer núcleo de la placa. El invitado carece de red y de
un segundo controlador de almacenamiento. El WinPE auxiliar intervino al
agregar el controlador a la copia de Windows apagada. Queda fuera de los
arranques que se miden aquí.

### Control y preparación

El mismo firmware del 47, la misma partición EFI, el mismo piloto y el
volumen NTFS del 46 sin el miniport volvieron a producir
`INACCESSIBLE BOOT DEVICE`. También ocurrió con el modelo que añade
demoras. En este último caso el contador de lecturas del kernel se
quedó en cero. Con el controlador instalado y las mismas demoras se
observaron lecturas después de la salida de UEFI.

Durante la preparación del cliente, Windows mostró la fase de dispositivos
y pidió reiniciar a los 3191 segundos. El miniport efectuó 9 819 782
lecturas de sector, sin errores registrados. Con la VM apagada se
reprodujeron los cambios de NTFS en una imagen hija. Se comprobó la
carga de `oelab.sys`, la ausencia de la marca `MiniNT` y el estado
[`IMAGE_STATE_SPECIALIZE_RESEAL_TO_OOBE`](https://learn.microsoft.com/en-us/windows-hardware/manufacture/desktop/windows-setup-states?view=windows-11).
La partición EFI se preparó por separado, sin entradas de la máquina
auxiliar. El punto de partida de las pruebas en frío fue esa primera
configuración pendiente, con el invitado apagado.

### Por qué la pantalla podía quedar negra

La primera prueba en frío mostró «Un momento…» y se quedó con todos
los píxeles en negro a los 724,7 segundos. Windows siguió ejecutándose.
En el registro de energía quedó el evento 566, con el campo
`MonitorReason` igual a 12. Corresponde a `MonitorRequestReasonIdleTimeout`
en `winnt.h` del SDK 10.0.26100.0. El asistente registró
`FirstWebAppVisible OobeRegion` otros 786 segundos después. La captura
siguió negra. Al detener la observación, el miniport contabilizaba
6 319 750 lecturas de sector y cero errores. Los registros también
muestran servicios que excedieron su plazo y cierres de AppReadiness
y Explorer. Llegar a una página del asistente no acredita que todos
los servicios estén operativos.

Para observar el arranque sin teclado se cambió el
[tiempo de inactividad de la pantalla](https://learn.microsoft.com/en-us/windows-hardware/customize/power-settings/display-settings-display-idle-timeout)
en otra imagen hija limpia. El plan equilibrado del invitado tenía
valores predeterminados de 600 segundos con alimentación externa y 300
con batería. Se fijaron ambos en 10 800 segundos. Se verificó que los
valores anteriores del registro seguían presentes y que el único ajuste
nuevo era `VIDEOIDLE`. El controlador, la partición EFI y el firmware
permanecieron iguales. El cambio se aplicó solo al Windows del laboratorio.

### Arranque en frío con la imagen preparada

La nueva carpeta contiene dos archivos, un total de **822 935 616 bytes**.
Se reconstruyeron y compararon los 66 GiB lógicos completos. El piloto
de 16 MiB produjo `3E8673D43A6371EF`. El mapa sumó 216 266 páginas
almacenadas, 203 841 en la base y 12 425 en la actualización. El modelo
incluyó 89 archivos de relleno para igualar la ocupación previa de la
tarjeta. Después de agregar la actualización quedaron 13 092 159 488
bytes libres en el modelo.

**Primer intento con el monitor encendido.** Se observó «Un momento…»
hasta que se detuvo la VM desde el PC a los 3748,6 segundos. El registro
del asistente muestra una excepción al cargar `SpeechRecognition`.
También hubo dos cierres de Explorer y tres de ShellHost. No se registró
la navegación a la pantalla de región. El miniport leyó 6 184 582 sectores
y no informó errores. Estos datos no bastan para atribuir la espera a
una sola causa. La ejecución cuenta como incompleta.

**Segundo intento con la misma imagen.** Se partió otra vez del disco
limpio con la misma CPU, firmware, BCD, controlador y tarjeta simulada.
Durante este arranque se observaron la pantalla y los contadores sin
extraer registros de Windows ni comparar discos en paralelo. La prueba
avanzó hasta «¿Es el país o región adecuado?» con **México** resaltado.
No se pulsó «Sí». Las diferencias de tiempo entre ejecuciones no permiten
atribuir el cambio a una única causa.

| Observación en pantalla | Tiempo desde el inicio de la VM |
| --- | ---: |
| «Un momento…» | 8 min 18 s |
| Lista de países con México seleccionado | 46 min 19 s |
| Página completa con ilustración y botón «Sí» | 46 min 35 s |
| Cierre desde el PC con la página todavía visible | 47 min 55 s |

El miniport contabilizó 112 565 solicitudes y **6 076 678 lecturas de
sector** mediante `CMD17`, con cero errores de transporte. Atendió
escrituras por 1 120 385 sectores en RAM, incluidas las reescrituras.
Al cerrar se validaron 79 020 páginas de 4 KiB. Había 532 295 sectores
modificados de NTFS y 122 de la ESP virtual. Todos quedaron dentro de
estas dos particiones. La VM no usó un disco auxiliar, NVMe ni VirtIO.

El registro de Windows confirma `FirstWebAppVisible OobeRegion`, sin
transición de pantalla por inactividad. También recoge dos cierres de
Explorer, tres de ShellHost, uno de AppReadiness y un tiempo de espera
agotado del administrador de servicios (evento 7009). Llegar al asistente
es compatible con esos fallos. No se registró en este arranque la
excepción de reconocimiento de voz observada en el anterior.

Es una demostración de acceso al volumen de Windows después de UEFI en
el modelo de la placa. No demuestra entrada táctil, arranque hasta el
escritorio, conservación de cambios ni repetibilidad en cada encendido.

El [registro de las pruebas](../evidence/windows-11-lab-47.json) separa
los controles, la preparación, los tiempos del anfitrión y los arranques
en frío. Los tiempos incluyen el firmware y la espera de 12 segundos.
Dependen de la carga del PC, de la emulación y de las demoras de cada
perfil. La medida de [CMD17 en el OPPO](MICROSD.md#stream-en-el-oppo-a-13-mhz)
corresponde a EDK2 a 13 MHz. El rendimiento de PIO de Windows a 48 MHz
sigue sin medirse en el teléfono.

### Comprobación del contenedor local

El firmware evaluado en la VM se comparó con el resultado de descomprimir
el contenedor privado. Conviene construir y validar el contenedor en el
mismo entorno. Al hacerlo con Python 3.13 en Linux y 3.11 en Windows se
observó un byte de sistema operativo distinto en las cabeceras gzip del
firmware y del ramdisk. El código de validación detectó esa diferencia
al reconstruir el contenedor. El contenido descomprimido y la secuencia
comprimida después de las cabeceras coincidieron. El contenedor de Windows
pasó la validación completa en su entorno.

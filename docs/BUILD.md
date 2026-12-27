# Compilación inicial de la biblioteca

Esta etapa compila **OppoPlatformLib como objeto ARM64**. No genera una imagen
UEFI completa ni un archivo para flashear. La biblioteca no accede a MMIO ni
escribe memoria física; describe el SoC y comprueba regiones propuestas de carga.

Se necesitan Linux/WSL, GCC para el PC, `aarch64-linux-gnu-gcc`, binutils ARM64,
Python 3 y una copia revisada de EDK2. La prueba inicial utilizó las cabeceras
MdePkg de EDK2 `b03a21a63e3bd001f52c527e5a57feddb53a690b`, que coincidían con el
commit upstream aunque la copia del laboratorio G20 tuviera otros cambios.

```bash
EDK2_HEADERS=/ruta/a/edk2 bash scripts/build_platform_lib.sh
```

La salida privada de compilación permanece en `.build/platform/`.

El script ejecuta comprobaciones C de límites de región, reservas, extremos,
desbordamientos y mapas no verificados. Después produce un objeto ELF64 AArch64
y ejecuta las pruebas Python de la selección del dispositivo, umbral de batería,
lectura CRLF, límites del DTB y filtrado de campos privados.

Para reproducir el inventario desde un respaldo propio, fuera del repositorio:

```console
python scripts/inspect_platform.py /ruta/al/boot.bin --output evidence/stock-platform.json
```

El extractor admite el contenedor Android DT table usado dentro del boot v2 de
referencia. No publica argumentos de arranque, identificadores ni el DTB completo.
El DTB estático no reemplaza el mapa que LK modifica y entrega al kernel.

`collect_device.py` solo realiza lecturas ADB sobre un número de serie explícito.
Exige un directorio privado fuera del repositorio y al menos 20 % de batería.
En el Android stock probado, SELinux bloquea las propiedades del árbol activo;
una captura vacía o con errores no se acepta como evidencia de hardware.

`probe_stock_ram_boot.py` es una herramienta de sesión activa para imágenes
originales con SHA-256 fijado. No debe ejecutarse en automatizaciones. El fallo
de LK observado deja esa vía pendiente de investigación; no se debe considerar
un mecanismo de arranque temporal ya disponible para el port.

## BGRT y diagnósticos de Linux

La biblioteca BGRT tiene una compilación independiente, con las mismas
cabeceras revisadas de EDK2:

```bash
EDK2_HEADERS=/ruta/a/edk2 bash scripts/build_bgrt_lib.sh
```

Compila un ejecutable de comprobación para el PC y un objeto AArch64 en
`.build/bgrt/`. Se puede pasar al script la ruta de un BMP privado para validar
también la salida del extractor local. No instala ACPI ni utiliza el teléfono.
Los detalles de integración pendiente están en [LOGO_BGRT.md](LOGO_BGRT.md).

El PID 1 de diagnóstico se construye como ejecutable estático de Linux:

```bash
bash scripts/build_capture_init.sh
```

Requiere además `qemu-aarch64`. La prueba de QEMU comprueba exclusivamente el
rechazo de una invocación que no sea PID 1; no arranca un sistema emulado. La
salida se guarda en `.build/diagnostic/`. Los preparadores de recovery generan
archivos privados en PC y no producen una imagen EDK2. Solo se permite el PID 1
mínimo revisado, con selección explícita y entrada directa al recovery; los
candidatos que conservan el ramdisk OEM siguen suspendidos por el incidente en
[RECOVERY_DIAGNOSTICS.md](RECOVERY_DIAGNOSTICS.md).

El receptor selecciona VID/PID e identidad de desarrollo alfanumérica. La captura
se guarda fuera de Git. Para analizar una captura propia sin operar el teléfono:

```console
python scripts/analyze_diagnostic.py --private-capture /ruta/privada/captura --output /ruta/resumen.json
```

El analizador publica únicamente campos de hardware permitidos. Contrasta el
framebuffer activo con el FDT y sus reservas; conserva las declaraciones
contradictorias sin utilizarlas como prueba de un GOP nativo.

## Framebuffer propio y bibliotecas EDK2

`OppoFrameBufferLib` implementa las cuatro operaciones BLT sobre un búfer ya
mapeado: relleno, búfer a vídeo, vídeo a búfer y copia de vídeo solapada. Valida
límites y tamaños, convierte BGR de BLT a RGBX/BGRX y conserva el padding del
stride. Permite escribir alfa opaca para el canal que declara el ioctl de Linux.
El llamador deberá validar y mapear el framebuffer y tratar las cachés. La
biblioteca no programa la pantalla ni instala por sí misma un protocolo GOP.

```bash
EDK2_HEADERS=/ruta/edk2 bash scripts/build_framebuffer_lib.sh
```

Las pruebas usan ASan/UBSan, guardas, colores conocidos, la geometría medida
del OPPO y todas las copias de rectángulos válidas de una superficie pequeña.
Después se compila el objeto AArch64. Ninguna prueba usa memoria del teléfono.

Las seis bibliotecas también se construyen con el sistema de EDK2:

```bash
EDK2_SOURCE=/ruta/edk2 bash scripts/build_edk2_libraries.sh
```

Se requiere BaseTools compilado y los submódulos que exige el núcleo EDK2. La
revisión utilizada emplea el perfil `GCC`, no el antiguo `GCC5`. El DSC de
validación solo genera archivos de biblioteca, sin FD/FV ni imagen arrancable.
La salida del build se comprueba además por su marca de finalización y por los
seis archivos producidos.

La entrada ARM64 original tiene pruebas independientes de sistema QEMU en EL1
y EL2, descritas en [NATIVE_ENTRY.md](NATIVE_ENTRY.md).

## Lector FDT propio

`OppoFdtLib` interpreta cabecera, tokens, rutas de propiedades y tabla de
reservas con lecturas byte a byte. No incorpora libfdt ni implementaciones
externas al proyecto. Valida límites, bloques separados, profundidad, orden de
propiedades y terminación; rechaza propiedades o nodos seleccionados ambiguos.

```bash
EDK2_HEADERS=/ruta/edk2 bash scripts/build_fdt_lib.sh
EDK2_HEADERS=/ruta/edk2 bash scripts/build_fdt_lib.sh /ruta/privada/runtime.dtb
```

El segundo comando opcional contrasta el archivo privado de esta captura con
los hechos públicos esperados: MT6779, banco de 6 GiB y método PSCI `smc`. Solo
lee el archivo; no ejecuta SMC ni usa el teléfono. Las pruebas sintéticas cubren
todos los truncamientos, propiedades duplicadas, reservas superpuestas y 4096
alteraciones deterministas bajo ASan/UBSan. El objeto AArch64 no tiene símbolos
externos pendientes. Esto prepara la inspección de la entrega de LK; no construye
un mapa UEFI ni valida acceso físico.

## Interpretación propia de la entrega de LK

`OppoHandoffLib` utiliza únicamente las bibliotecas propias de FDT y plataforma.
Interpreta bancos RAM, reservas fijas, initrd, tags de framebuffer y la interfaz
PSCI declarada. Distingue reservas dinámicas y nodos sin dirección resuelta; no
los presenta como memoria disponible. Una dirección física de FDT suministrada
por el llamador se comprueba contra RAM y se añade a las exclusiones.

```bash
EDK2_HEADERS=/ruta/edk2 bash scripts/build_handoff_lib.sh
EDK2_HEADERS=/ruta/edk2 bash scripts/build_handoff_lib.sh /ruta/privada/runtime.dtb
```

La prueba opcional usa la captura privada existente: un banco de 6 GiB,
17 reservas explícitas —incluido initrd—, seis dinámicas y un nodo comprobado
vacío, sin propiedades. Distingue ese marcador vacío de una reserva incompleta
con propiedades. Conserva la discrepancia entre los dos tags de pantalla. Las pruebas
con ASan/UBSan comprueban exclusiones, estados de recursos, argumentos inválidos,
512 alteraciones y que un fallo deje intacta la salida. La biblioteca no ejecuta
SMC, no crea HOBs y no programa cachés, memoria física ni pantalla.

## Primer plan de memoria propio

`OppoMemoryPlanLib` propone únicamente la imagen y un pool inicial, con exclusiones
fijas redondeadas a páginas. Los nodos `no-map` y la tabla de reservas se tipan
como `EfiReservedMemoryType`; los otros datos fijos usan `EfiBootServicesData`.
Las solicitudes dinámicas se difieren al sistema operativo según
[DTSpec 3.5.4](https://devicetree-specification.readthedocs.io/en/latest/chapter3-devicenodes.html#reserved-memory-and-uefi).
No se asignan como reservas UEFI. Los nodos no vacíos sin dirección o tamaño y
las exclusiones redondeadas superpuestas hacen fallar el plan.

El perfil de arranque ACPI desde microSD conserva también las demás reservas
estáticas como `EfiReservedMemoryType`, porque Windows recibe ACPI y el mapa
UEFI. FDT e initrd siguen siendo datos temporales del arranque. Esta decisión
de propiedad no modifica los mapeos de SEC. La comparación de ambos perfiles
sobre la captura comprueba que dos regiones (516 KiB) cambian de tipo, con los
mismos límites y mapeos de SEC.

```bash
EDK2_HEADERS=/ruta/edk2 bash scripts/build_memory_plan_lib.sh /ruta/privada/runtime.dtb
```

La comprobación de PC contrasta una propuesta de imagen de 8 MiB y pool de
64 MiB con la captura: resultan 19 regiones protegidas, incluidas imagen, FDT e
initrd. La dirección FDT de esta prueba es suministrada, no un x0 nativo medido.
No se reserva memoria física, no se crean HOBs ni tablas MMU y no se describe
todavía toda la RAM disponible para un sistema operativo.

## Prototipo integrado de firmware nativo

Este objetivo de compilación incorpora la SEC, GOP, servicios iniciales y BDS
propios junto al núcleo EDK2 y su Shell. Produce un FD privado de 8 MiB, sin
empaquetarlo como recovery y sin utilizar el teléfono. Requiere el mismo EDK2
revisado, BaseTools y el compilador cruzado AArch64.

```bash
EDK2_SOURCE=/ruta/edk2 bash scripts/build_native_firmware.sh
python scripts/inspect_native_firmware.py \
  .build/native/integration/OPPONATIVE.fd \
  --output .build/native/host-inspection.json
EDK2_HEADERS=/ruta/edk2 bash scripts/test_gop.sh
```

El log está en `.build/native/build.log`. La compilación exige salida correcta,
marca `- Done -` y presencia del FD. El inspector comprueba su estructura y
el salto directo hasta la SEC; no ejecuta la imagen. La prueba GOP utiliza el
controlador real con RAM y servicios UEFI simulados bajo ASan/UBSan.

El script reparte el trabajo entre módulos de EDK2 y objetos de GNU make.
Selecciona hasta ocho módulos y hasta cuatro objetos por módulo, sin superar
el número de CPU lógicas disponibles; muestra el presupuesto al empezar.
`NATIVE_MODULE_JOBS` y `NATIVE_OBJECT_JOBS` permiten reducirlo o redistribuirlo.
En WSL, guardar las dependencias y la salida en un sistema de archivos Linux
puede reducir las esperas de acceso a muchos archivos pequeños. En este
laboratorio ese sistema reside en una imagen privada guardada en G:, para
mantener allí los archivos voluminosos. El porcentaje de CPU durante la copia,
generación de metadatos o enlazado puede ser inferior al del compilador.

Para construir únicamente la variante de prueba corta de SEC, sin ejecutar
DXE ni la Shell al entrar:

```bash
NATIVE_ENTRY_PROBE=1 EDK2_SOURCE=/ruta/edk2 bash scripts/build_native_firmware.sh
```

La siguiente variante usa `NATIVE_MMU_PROBE=1`, con salida en
`.build/native/mmu-probe/`. Ejecuta cambio de pila, HOBs y mapa inicial y
comprueba que SCTLR tenga activos MMU, caché de datos y caché de instrucciones.
Intenta mostrar azul y blanco y solicita reset a los diez segundos, antes de
DXE. Ambos selectores de prueba son mutuamente excluyentes. El empaquetador
requiere `--probe-stage mmu` y el marcador correspondiente dentro de SEC;
rechaza intercambiarlo con la fase `handoff` o el firmware integrado.

`prepare_native_lab.py` empaqueta por separado la variante integrada de
laboratorio. Exige el marcador del BDS de 90 segundos y ausencia de marcadores
de parada en SEC. Conserva gzip, ramdisk vacío y comprobaciones de transporte,
firmware original y hashes de fuentes; no utiliza el teléfono. La sesión física
requiere el selector explícito `--execute-native-firmware-lab`. El primer
intento se detuvo antes de observar BDS/Shell: ese temporizador no es una vía
de recuperación validada.

La variante integrada también debe contener el productor PCD con DEPEX
incondicional `TRUE; END`. El inspector comprueba los bytes emitidos en el
FFS y rechaza la dependencia circular identificada en la segunda prueba física.
El cambio se limita a la biblioteca PCD del productor; los consumidores
conservan la biblioteca dinámica y sus dependencias.

El renderer de diagnóstico de texto propio tiene una prueba separada en PC:

```bash
EDK2_HEADERS=/ruta/edk2 bash scripts/test_debug_log.sh
```

Usa páginas virtuales sintéticas protegidas, sin operar el teléfono. El
formateador es un stub acotado para las pruebas; la compilación ARM64 utiliza
el PrintLib genérico de EDK2. Véase la reserva de la página y los límites de
este diagnóstico en [NATIVE_FIRMWARE.md](NATIVE_FIRMWARE.md#diagnóstico-de-texto-propio).

El servicio propio que declara las cápsulas no compatibles también se verifica
con el controlador real y tablas UEFI sintéticas bajo ASan/UBSan:

```bash
EDK2_HEADERS=/ruta/edk2 bash scripts/test_runtime_services.sh
```

Comprueba el orden de registro, los argumentos inválidos y que ninguna solicitud
consuma o modifique el payload. No emula el CRC del núcleo ni usa el teléfono.

El BDS propio tiene una prueba con servicios sintéticos del PC:

```bash
EDK2_HEADERS=/ruta/edk2 bash scripts/test_bds.sh
```

Ejecuta el código real y simula el retorno de una aplicación ya descargada,
errores del evento y del temporizador, callback y contador con vuelta de rango.
Comprueba el orden de registro y liberación de temporales bajo ASan/UBSan.
También parte de modo de texto -1, ofrece modos que no incluyen 100×60 y exige
`SetMode` antes de `ClearScreen` y de cargar la Shell. Rechaza fallos de activación,
limpieza, consultas sin modos utilizables y geometrías fuera de los límites.
No ejecuta una Shell real ni interrupciones ARM y no sustituye la prueba física.

La aplicación Shell desactiva `PcdShellLibAutoInitialize` en su bloque de
componente: necesita enlazar sus protocolos después de instalarlos en UefiMain.
Su build también usa el registro de pantalla propio para hacer visibles asserts.
La inspección de PC contrasta la configuración generada y las ramas de
reinicialización emitidas en el PE incluido en el FD; no acredita su ejecución.

El FD y su log se copian a `.build/native/entry-probe/`; la variante normal usa
`.build/native/integration/`. La salida interna de EDK2 se comparte, por lo que
las compilaciones deben ejecutarse en secuencia. Estas variantes no se deben
intercambiar: `prepare_native_probe.py` exige el marcador propio dentro de SEC
y empaqueta solo la prueba corta en un directorio privado nuevo. Usa gzip para
el campo kernel de Android v2, tal como exige el LK inspeccionado. Las pruebas
de Python comprueban límites, integridad y que no se conserve el ramdisk OEM.

Las hipótesis y limitaciones del prototipo se describen en
[NATIVE_FIRMWARE.md](NATIVE_FIRMWARE.md). No hay controladores de entrada,
almacenamiento o USB nativo. Se observó retorno automático después del rechazo
de Shell, sin medir su plazo ni distinguir evento de contador; no garantiza
recuperación desde una aplicación bloqueada. Un build correcto no demuestra que
estos componentes funcionen en el OPPO. La prueba física requiere una estrategia
de retorno.

## Barrido aislado de 310 MiB del primer banco

El modo `NATIVE_RAM_SWEEP_LAB=3` prueba exclusivamente las 31 franjas de 10 MiB. Para validar la política de SEC y el verificador de DXE en PC se necesitan los encabezados de EDK2, dtc, GCC y Clang con destino ARM64, QEMU AArch64, AAVMF, mtools, dosfstools y sfdisk.

```sh
export EDK2_HEADERS=/ruta/a/edk2
bash scripts/test_lk_inventory.sh
bash scripts/test_qemu_hardware.sh
QEMU_RAM_GAP_RELOCATE=1 bash scripts/test_qemu_hardware.sh
EDK2_SOURCE="$EDK2_HEADERS" NATIVE_RAM_SWEEP_LAB=3 bash scripts/build_native_firmware.sh
```

`test_lk_inventory.sh` admite como argumento opcional una copia privada del FDT de arranque para contrastar el plan con LK. Las dos máquinas virtuales ejecutan el verificador de DXE con planes sintéticos y comprueban la conservación de dos páginas testigo. La compilación produce `.build/native/ram-tail-lab/OPPONATIVE.fd`. El inspector exige los marcadores de SEC y BDS de este perfil, sin controlador de microSD ni entrega a un SO. El manifiesto privado registra `ram_tail_no_os_lab`.

En la placa, el rechazo del plan en SEC muestra el motivo durante unos diez segundos antes de solicitar reinicio. Si llega al barrido, BDS muestra `RAM TAILS`, el estado y los contadores durante unos 60 segundos. El plazo máximo previsto de 300 segundos desde BDS depende de que siga ejecutándose el firmware. [Criterios y límites de la prueba](HARDWARE_VALIDATION.md#barrido-aislado-de-las-31-franjas)

## RAM baja y alta para aplicaciones EFI en microSD

Para compilar el perfil de RAM con el controlador de microSD de laboratorio se usan estas opciones.

```sh
EDK2_SOURCE=/ruta/a/edk2 NATIVE_SD_BOOT_LAB=1 NATIVE_SD_POWER_LAB=1 \
  NATIVE_SD_FAST_READ_LAB=1 NATIVE_EXTRA_MEMORY_LAB=1 NATIVE_OS_RAM_LAB=1 \
  bash scripts/build_native_firmware.sh
```

El FD queda en `.build/native/sd-boot-os-ram-lab/OPPONATIVE.fd`. Si se añade `NATIVE_SD_ACPI_BOOT_LAB=1`, la salida es `.build/native/sd-acpi-boot-os-ram-lab/OPPONATIVE.fd`. El inspector distingue la política de RAM y la opción ACPI. El manifiesto privado comprueba ambas contra el firmware. [Intervalos y validación](HARDWARE_VALIDATION.md#ram-baja-y-alta-en-el-perfil-de-arranque-desde-microsd)

## Medición de RAM al salir de los servicios de arranque EFI

El perfil `NATIVE_RAM_HANDOFF_LAB=1` integra la aplicación AArch64 `RamHandoff` en el volumen de firmware y utiliza el mismo plan de páginas de LK que el perfil de arranque desde microSD. BDS carga la aplicación por su GUID. La medición funciona con la microSD retirada.

```sh
EDK2_SOURCE=/ruta/a/edk2 NATIVE_RAM_HANDOFF_LAB=1 bash scripts/build_native_firmware.sh
python3 scripts/test_ram_handoff_qemu.py /ruta/a/edk2/.build/OppoNative/RELEASE_GCC/AARCH64/RamHandoff.efi
```

El FD queda en `.build/native/ram-handoff-lab/OPPONATIVE.fd`. La prueba en Linux necesita QEMU AArch64 y AAVMF. Lee los siete renglones del framebuffer virtual, comprueba la suma de las clases de memoria y espera el reinicio. La opción `--memory-mib` permite cambiar la RAM de la máquina virtual.

## Inventario de SSPM y módem en SEC

El comparador acepta archivos locales de un arranque anterior. Las rutas a las capturas y el registro del controlador quedan fuera del repositorio. La sonda `lk-memory-probe` sólo consulta los datos entregados por LK y se detiene antes del mapa ampliado.

```sh
python3 scripts/inspect_lk_memory.py "$DTB" "$IOMEM" --dynamic-coverage --ssmr-log "$SSMR_LOG"
python3 scripts/inspect_sspm_boot.py "$PRELOADER_STRINGS"
python3 scripts/test_sspm_boot.py
EDK2_HEADERS=/ruta/a/edk2 bash scripts/test_lk_inventory.sh "$DTB"
EDK2_SOURCE=/ruta/a/edk2 NATIVE_LK_MEMORY_PROBE=1 bash scripts/build_native_firmware.sh
```

Buscar `sspm_fixed_owner_matches` y `dynamic_coverage.split_tails_conditional_on_sspm`. El comparador omite la proyección cuando no puede cotejar las reservas. En el FD de inventario, las líneas `LK SSPM PROFILE` y `LK SSPM BAND` exponen el resultado antes de la solicitud de reinicio a los diez segundos. El inventario no inicia Linux ni necesita microSD. En el [ensayo físico](HARDWARE_VALIDATION.md#inventario-de-sspm-y-perfil-de-recovery) se leyeron `SUCCESS`, `BAND=524288`, `PILOT=143304` y `FULL=322372` en KiB.

El análisis histórico es opcional. `PRELOADER_STRINGS` debe apuntar a un archivo privado de texto UTF-8 que conserve la secuencia de mensajes del preloader hasta LK y las tablas completas. El programa comprueba los dos bancos y la cobertura de cada tabla, y devuelve sólo un resumen. Con datos incompletos o incompatibles devuelve `rejected`. Las pruebas sintéticas funcionan sin archivos del teléfono.

## Medición de las 31 franjas en Linux

El perfil independiente `sd-linux-tail-lab` combina el plan de siete intervalos con las 31 franjas. El firmware sólo inicia Linux tras verificar las 79 360 páginas y su liberación en el mismo arranque. Este perfil requiere el kernel de diagnóstico ARM64 con EFI stub y el initramfs específico, con una CPU y ACPI.

```sh
EDK2_SOURCE=/ruta/a/edk2 NATIVE_SD_BOOT_LAB=1 NATIVE_SD_POWER_LAB=1 \
  NATIVE_SD_FAST_READ_LAB=1 NATIVE_EXTRA_MEMORY_LAB=1 NATIVE_OS_RAM_LAB=1 \
  NATIVE_SD_ACPI_BOOT_LAB=1 NATIVE_LINUX_RAM_LAB=1 NATIVE_LINUX_TAIL_LAB=1 \
  bash scripts/build_native_firmware.sh
media=$(EDK2_HEADERS=/ruta/a/edk2 NATIVE_LINUX_TAIL_LAB=1 bash scripts/prepare_linux_ram_media.sh /ruta/al/Image)
for flags in "--fence-candidates" "--fence-candidates --reserve-first-tail" ""; do
  python3 scripts/test_linux_ram_screen.py "$media" --tails --memory-mib 7168 --reserve-ssmr-mib 400 $flags
done
```

El FD se genera en `.build/native/sd-linux-tail-lab/OPPONATIVE.fd`. Los dos archivos de la tarjeta se preparan en `EFI/OPPO/TAILS`. El inspector exige la pareja de marcadores V2 de SEC y BDS, la ruta de Linux y el argumento `-- ram-tails`. Regenerar el initramfs para ver los dos contadores de SSPM. El FD por sí solo no actualiza la pantalla de Linux. Para interpretar los doce renglones hay que contrastar las [mediciones físicas anteriores](HARDWARE_VALIDATION.md#entrega-de-las-31-franjas-a-linux) y las [exclusiones esperadas](HARDWARE_VALIDATION.md#exclusiones-de-sspm-y-ssmr).

## Contadores de Linux y ampliación virtual de las franjas

La opción `NATIVE_LINUX_RAM_ACCOUNTING=1` prepara una variante del initramfs de `TAILS` con doce renglones en KiB. Mantiene el kernel y la línea de arranque. Se puede contrastar el registro de Linux 6.12.117 ARM64 con las zonas de memoria en PC y luego arrancar los tres mapas de cada tamaño en AAVMF.

```sh
export EDK2_HEADERS=/ruta/a/edk2
bash scripts/test_linux_boot_counts.sh
bash scripts/test_linux_zones.sh
bash scripts/test_lk_inventory.sh ${DTB:+"$DTB"}
python3 -B -m unittest discover -s scripts -p 'test_*.py'
accounting=$(NATIVE_LINUX_TAIL_LAB=1 NATIVE_LINUX_RAM_ACCOUNTING=1 \
  bash scripts/prepare_linux_ram_media.sh /ruta/al/Image)
for mib in 6400 7168; do
  python3 scripts/test_linux_ram_screen.py "$accounting" --tails --memory-mib "$mib" \
    --reserve-ssmr-mib 400 --fence-candidates --compare-prefixes
done
```

Comparar los cuatro SHA-256 de `inputs` entre ejecuciones. La aplicación `RESERVE.EFI` se crea sólo en el disco temporal de QEMU. Los modos `control`, `expanded` y `combined` cambian las reservas en la máquina virtual. El initramfs se limita a medir el mapa recibido. Para `--compare-split-band` usar el initramfs normal de `TAILS` del apartado anterior. [Resultados y condiciones](HARDWARE_VALIDATION.md#ampliación-de-30-franjas-en-qemu)

El [comparador de LK](#inventario-de-sspm-y-módem-en-sec) incluye `dynamic_coverage.prefixes_conditional_on_device_ownership` sólo si coincide la evidencia de recovery, reservas y solicitudes de la captura. El cálculo no modifica el mapa de la placa.

Para revisar una transcripción privada del control del teléfono, conservar las doce líneas desde `LINUX RAM ACCOUNTING KIB` hasta `RESET IN 60 SECONDS` y ejecutar `python3 scripts/linux_ram_accounting.py < "$TRANSCRIPCION"`. El analizador contrasta el mapa con las exclusiones de la placa, calcula el cambio respecto a los 3 617 740 KiB previos y muestra la distancia a los 5 746 096 KiB de Android. Un residuo distinto de cero queda visible y produce una salida de error. La procedencia de la foto se comprueba por separado.

Para reproducir el cálculo del [control físico del 14 de diciembre](HARDWARE_VALIDATION.md#cuenta-de-ram-en-el-cph2205) desde la raíz del proyecto se puede usar la transcripción sin datos personales.

```sh
python3 scripts/linux_ram_accounting.py < evidence/linux-ram-accounting-cph2205-2026-12-14.txt
```

## Zonas de ColorOS y comparación con recovery y SLOT

El [analizador](../scripts/inspect_coloros_zones.py) solo lee archivos. La primera orden reproduce la aritmética con los contadores públicos. La segunda requiere el directorio privado de tres lecturas filtradas y la captura original de recovery. Además coteja el FDT, las extracciones de `System RAM` y la traza del kernel. La comparación con SLOT emplea la transcripción del CPH2205.

```bash
python3 -B scripts/inspect_coloros_zones.py --verify
python3 -B scripts/inspect_coloros_zones.py --samples "$SAMPLES" --recovery "$CAPTURE" | \
  diff -u evidence/coloros-zones-cph2205-2026-12-24.json -
python3 -B -m unittest discover -s scripts -p 'test_coloros_zones.py'
```

Se utilizan `coloros-memory-01.json` a `coloros-memory-03.json`. Cada objeto privado contiene `time` en ISO 8601, comprobaciones de `battery` con `percent` y `usb_powered`, y las líneas filtradas en `meminfo` y `zoneinfo`. La tercera lectura confirma `normal` y `page_bytes`. Se exigen límites de zona, contadores de páginas y totales estables. Se omiten las marcas de tiempo, la batería, el intercambio y los contadores libres en el [informe público](HARDWARE_VALIDATION.md#zonas-de-coloros-en-el-cph2205).

### Recuento del recovery por dirección

El [recuento de páginas gestionadas](HARDWARE_VALIDATION.md#páginas-gestionadas-por-el-recovery-de-fábrica) usa el mismo directorio privado `CAPTURE` del análisis de los extremos del segundo banco. La primera orden comprueba con datos públicos los intervalos y la aritmética. La segunda vuelve a procesar la captura privada completa. Ambas trabajan en la PC.

```bash
python3 -B scripts/inspect_recovery_pages.py --verify
python3 -B scripts/inspect_recovery_pages.py --capture "$CAPTURE" | \
  diff -u evidence/recovery-pages-2026-12-25.json -
python3 -B -m unittest discover -s scripts -p 'test_recovery_pages.py'
```

### Alcance de los bloques de SSPM

```bash
python3 -B scripts/inspect_sspm_blocks.py --verify
python3 -B -m unittest discover -s scripts -p 'test_sspm_blocks.py'
```

La primera orden usa las mediciones públicas de la [tabla](../evidence/sspm-layout-2026-12-15.json) y las [barreras](../evidence/low-owners-2026-12-24.json). Recalcula cada solapamiento de los [tres tramos](HARDWARE_VALIDATION.md#alcance-de-los-bloques-de-sspm) y coteja el resultado guardado. Las pruebas lo contrastan por páginas. Para volver a comprobar la configuración, los recursos del árbol y la imagen de fábrica en privado, usar `--capture "$CAPTURE" --backups "$BACKUPS"` en lugar de `--verify`. Las entradas son las mismas de los análisis de propietarios y de la tabla. Ambos modos trabajan en la PC.

### Verificación de las muestras de CMA

```bash
python3 -B scripts/inspect_coloros_cma.py --verify
python3 -B -m unittest discover -s scripts -p 'test_coloros*.py'
```

La primera orden valida los datos publicados de las zonas y vuelve a calcular los [límites](HARDWARE_VALIDATION.md#páginas-libres-de-cma-y-límites-por-zona). Las pruebas enumeran todas las asignaciones de hasta ocho páginas en tres estados, ausentes, presentes sin gestionar y gestionadas. Contrastan los extremos alcanzables con las fórmulas para cada tamaño de región.

La opción `--samples "$SAMPLES"` permite volver a leer los tres archivos privados `coloros-cma-01.json` a `coloros-cma-03.json`. Cada archivo contiene `time`, `percent`, `usb_powered`, `normal`, `page_bytes`, `zoneinfo` y los dos textos filtrados de `meminfo` en `before` y `after`. Los contadores libres pueden cambiar. La geometría y los totales se cotejan con las mediciones anteriores. Ninguna orden accede al teléfono.

## Comparación de la memoria del módem entre modos

El [analizador de CCCI](../scripts/inspect_modem_memory.py) usa las mismas entradas privadas que el análisis del servicio de SSPM. `LOGR` es el archivo de texto con el registro de LK y recovery. `LOGA` y `LOGB` son dos registros históricos de intentos de Android. El análisis es local. No requiere acceso al teléfono.

```bash
python3 -B scripts/inspect_modem_memory.py "$BACKUPS" "$CAPTURE" "$COMPACT" \
  "$LOGR" "$LOGA" "$LOGB" | diff -u evidence/modem-memory-2026-12-24.json -
python3 -B -m unittest discover -s scripts -p 'test_modem_memory.py'
bash scripts/test_lk_inventory.sh "$CAPTURE/runtime.dtb"
```

Sin las capturas privadas se pueden repetir las pruebas de Python y ejecutar `bash scripts/test_lk_inventory.sh` con los FDT sintéticos. El [informe](HARDWARE_VALIDATION.md#memoria-del-módem-en-dos-modos-de-arranque) expresa superposiciones entre mapas de arranques diferentes.

## Cuenta de la RAM restante y tabla de SSPM

El [límite con SSMR reservado](HARDWARE_VALIDATION.md#límite-con-ssmr-reservado) se calcula en PC. `CAPTURE` identifica una captura privada completa del diagnóstico de memoria con traza inicial. `BACKUPS` contiene las copias originales `boot.bin`, `recovery.bin`, `lk.bin` y `lk2.bin`. Los programas abren archivos locales en modo de lectura.

```sh
python3 -B scripts/inspect_ram_budget.py "$CAPTURE"
python3 -B scripts/inspect_sspm_layout.py "$BACKUPS" "$CAPTURE"
python3 -B -m unittest discover -s scripts -p 'test_ram_budget.py'
python3 -B -m unittest discover -s scripts -p 'test_sspm_layout.py'
```

Los dos primeros comandos requieren los archivos privados. Las pruebas públicas usan la transcripción del arranque EFI, los informes sin identificadores y entradas sintéticas. Se comprueban la partición por páginas, el residuo de la cuenta, el perfil de compilación del kernel de fábrica y los cambios de tamaño o dirección de SSPM. Los cálculos no alteran el mapa de EDK2.

Para reconstruir [las asignaciones en ambos extremos del banco](HARDWARE_VALIDATION.md#páginas-del-kernel-en-los-extremos-del-segundo-banco), usar la misma captura privada en el primer comando. La prueba pública del segundo comprueba la transcripción reducida, el redondeo a páginas y el rechazo de conflictos con el último propietario de la DRAM.

```sh
python3 -B scripts/inspect_rank_edges.py "$CAPTURE"
python3 -B -m unittest discover -s scripts -p 'test_rank_edges.py'
```

## Propietarios de RAM baja y servicio de SSPM

Las pruebas públicas reconstruyen [las restricciones de los ocho intervalos](HARDWARE_VALIDATION.md#solicitudes-que-alcanzan-los-ocho-intervalos-bajos) y ejecutan casos de registro sintéticos.

```sh
python3 -B scripts/test_low_owners.py
python3 -B scripts/test_sspm_service.py
```

El contraste privado requiere `CAPTURE` y `BACKUPS` del apartado anterior. `COMPACT` identifica la carpeta del recovery anterior con `runtime.dtb` e `iomem.txt` y el initrd de 332 556 bytes. `LK_LOG` contiene las cadenas de LK y del kernel de ese perfil de recovery. `LOG_A` y `LOG_B` corresponden a dos registros de Android en modo 0.

```sh
python3 -B scripts/inspect_low_owners.py "$CAPTURE" | \
  diff -u evidence/low-owners-2026-12-24.json -
python3 -B scripts/inspect_sspm_service.py "$BACKUPS" "$CAPTURE" "$COMPACT" "$LK_LOG" "$LOG_A" "$LOG_B" | \
  diff -u evidence/sspm-service-2026-12-24.json -
```

## Escenarios de video y ciclos de CMA

La [comprobación de la configuración de SSMR](HARDWARE_VALIDATION.md#uso-previsto-de-los-400-mib-de-ssmr) lee las copias locales, la captura de recovery y los dos registros de inicio históricos del CPH2205. El informe omite el contenido de los registros. Las pruebas unitarias generan entradas sintéticas.

```sh
python3 -B scripts/inspect_ssmr_features.py "$BACKUPS" "$CAPTURE" "$BOOT_LOG_A" "$BOOT_LOG_B"
python3 -B -m unittest discover -s scripts -p 'test_ssmr_features.py'
python3 -B -m unittest discover -s scripts -p 'test_cma_cycle_checks.py'
```

El [ensayo de asignación en QEMU](HARDWARE_VALIDATION.md#ciclos-de-asignación-de-cma-en-qemu) requiere un kernel ARM64 de páginas de 4 KiB con EFI, CMA y carga y descarga de módulos. Usar las cabeceras de compilación de la misma versión, con `Module.symvers`. Se probó con Debian `6.12.117+deb13-arm64`. Se necesitan las herramientas de compilación cruzada con prefijo `aarch64-linux-gnu-`, Clang, LLD, `dtc` con utilidades FDT, `cpio`, `gzip`, QEMU y AAVMF con Shell. El argumento opcional `--code` selecciona otra ruta para `AAVMF_CODE.fd`.

```sh
export EDK2_HEADERS="$PWD/third_party/edk2"
bash scripts/test_linux_cma_cycle.sh "$KERNEL" "$HEADERS" --memory-mib 7168 --smp 2 --jobs 2
bash scripts/test_linux_cma_cycle.sh "$KERNEL" "$HEADERS" --memory-mib 6400 --smp 8 --jobs 2
```

Cada comando compila dos módulos exclusivos del invitado, prepara siete árboles de prueba y guarda los registros de consola y `results.json` en un directorio nuevo de `.build/hardware/cma-cycle.*/guest.*`. Para comparar ambas máquinas con las mismas imágenes, usar el directorio `cma-cycle.*` del primer comando como `FIXTURE` al ejecutar `python3 -B scripts/test_linux_cma_cycle.py "$KERNEL" "$FIXTURE" --memory-mib 6400 --smp 8`. La función `summarize` exige las mismas huellas de AAVMF, kernel, initramfs y las dos aplicaciones EFI en los informes comparados. Los binarios se usan exclusivamente en QEMU.

## Indicadores de SPM en SEC

El [ensayo de SPM](HARDWARE_VALIDATION.md#indicadores-de-spm-en-sec) se reproduce en la PC con el entorno de [AUDIT en QEMU](#el-firmware-nativo-de-audit-en-qemu). Definir `TOOLS` en el volumen de trabajo, con el archivo fuente de Debian verificado y una ruta `spm-machine` nueva. Este modelo prescinde del disco y de Linux.

```bash
export EDK2_SOURCE="$PWD/third_party/edk2" EDK2_HEADERS="$PWD/third_party/edk2"
bash scripts/test_ram_isolation.sh
bash scripts/test_spm_observation.sh
python3 -B -m unittest discover -s scripts -p 'test_spm_screen.py'
NATIVE_LK_MEMORY_PROBE=1 NATIVE_SPM_PROBE=1 bash scripts/build_native_firmware.sh
out=.build/native/lk-spm-probe
sec="$EDK2_SOURCE/.build/OppoNative/RELEASE_GCC/AARCH64/OppoReno5LitePkg/Sec/OppoSec/DEBUG/OppoSec.dll"
aarch64-linux-gnu-objdump -d "$sec" > "$out/sec.dis"
python3 -B scripts/check_sec_stack.py "$out/sec.dis"
lab="$TOOLS/spm-machine"
python3 -B scripts/build_ram_machine.py --spm "$TOOLS/qemu_10.0.13+ds.orig.tar.xz" "$lab" -j 6
python3 -B scripts/run_spm_machine.py "$lab/build/qemu-system-aarch64" "$out/OPPONATIVE.fd" --jobs 2
```

El constructor limita el perfil de SPM a la entrada de inventario. Selecciona por sí mismo las lecturas de aislamiento. El inspector exige un único marcador de fase, `spm`, y un plazo de 60 segundos. La reconstrucción local puede cambiar la huella del FD. Comparar los cuatro casos con el [registro](../evidence/spm-machine-2026-12-26.json).

Para revisar una transcripción, ejecutar `python3 -B scripts/inspect_spm_screen.py < panel.txt` con las doce líneas de `LK SPM` a `RESET` en mayúsculas. El lector comprueba máscaras, recuentos y coherencia entre columnas. Para contrastar la foto del OPPO, usar `python3 -B scripts/inspect_spm_screen.py < evidence/lk-spm-cph2205-2026-12-26.txt` y comparar con el campo `measured` del [registro físico](../evidence/lk-spm-cph2205-2026-12-26.json). Conservar `BAD` y `LATE` incluso si hay incidencias. La pantalla de rechazo tiene tres líneas y se registra aparte. Ninguno de estos pasos modifica el OPPO.

## Lectura de aislamiento y límites del segundo banco

El perfil de inventario toma cinco muestras de sólo lectura de los ocho registros de aislamiento, separadas por medio segundo. No genera memoria adicional para DXE. Se detiene en SEC y solicita un reinicio a los 60 segundos. En PC se puede validar la transcripción y reproducir las mutaciones de registros y FDT.

```sh
export EDK2_SOURCE="$PWD/third_party/edk2" EDK2_HEADERS="$PWD/third_party/edk2"
bash scripts/test_ram_isolation.sh
bash scripts/test_lk_inventory.sh "$CAPTURE/runtime.dtb"
NATIVE_LK_MEMORY_PROBE=1 NATIVE_ISOLATION_PROBE=1 bash scripts/build_native_firmware.sh
out=.build/native/lk-isolation-probe
sec="$EDK2_SOURCE/.build/OppoNative/RELEASE_GCC/AARCH64/OppoReno5LitePkg/Sec/OppoSec/DEBUG/OppoSec.dll"
aarch64-linux-gnu-objdump -d "$sec" > "$out/sec.dis"
python3 -B scripts/check_sec_stack.py "$out/sec.dis"
python3 -B scripts/inspect_ram_isolation.py < evidence/lk-isolation-cph2205-2026-12-24.txt
python3 -B -m unittest discover -s scripts -p 'test_isolation_screen.py'
```

En las máscaras `FAULT`, `CHANGE` y `LAST`, los bits 0 a 7 corresponden en orden a PWR, PWR2, MD, CONN, EN, ACK, EN2 y ACK2. `FAULT` reúne los fallos de todas las muestras. `CHANGE` señala si una palabra se apartó de la primera lectura. `LAST` describe la lectura final. Los bits se asignan en el orden de lectura de los registros. La pantalla agrupa las dos solicitudes en una misma línea y las dos confirmaciones en otra.

La comparación virtual de ambos límites utiliza los archivos de RANK del apartado siguiente. `CAPTURE` corresponde a la captura privada de recovery y `IMAGE` al kernel ARM64 verificado.

```sh
python3 -B scripts/inspect_rank_edges.py "$CAPTURE"
rank=$(NATIVE_LINUX_TAIL_LAB=1 NATIVE_LINUX_RAM_ACCOUNTING=1 \
  NATIVE_LINUX_HIGH_LAB=1 NATIVE_LINUX_RANK_LAB=1 bash scripts/prepare_linux_ram_media.sh "$IMAGE")
for mem in 6400 7168; do
  for cpu in 2 8; do
    python3 -B scripts/test_linux_ram_screen.py "$rank" --tails --compare-edges \
      --memory-mib "$mem" --smp "$cpu" --reserve-ssmr-mib 400 --fence-candidates
  done
done
python3 -B -m unittest discover -s scripts -p 'test_linux_edges.py'
```

## Duración de los búferes y orden de los avisos de EMI

Usar las capturas del apartado [Propietarios de RAM baja y servicio de SSPM](#propietarios-de-ram-baja-y-servicio-de-sspm). Los dos analizadores comparan archivos privados con el kernel original. Las pruebas unitarias de geometría, orden y rechazo de registros incompletos solo requieren el repositorio público.

```sh
python3 -B scripts/inspect_lk_buffers.py "$BACKUPS" "$CAPTURE" "$COMPACT" "$LK_LOG" | \
  diff -u evidence/lk-buffers-2026-12-24.json -
python3 -B scripts/inspect_emi_timeline.py "$BACKUPS" "$CAPTURE" "$COMPACT" "$LK_LOG" "$LOG_A" "$LOG_B" | \
  diff -u evidence/emi-timeline-2026-12-24.json -
python3 -B -m unittest discover -s scripts -p 'test_lk_buffers.py'
python3 -B -m unittest discover -s scripts -p 'test_emi_timeline.py'
```

Los [dos búferes](HARDWARE_VALIDATION.md#dos-búferes-devueltos-por-lk) y el [orden de los mensajes de EMI](HARDWARE_VALIDATION.md#orden-de-los-avisos-de-emi) se estudian de forma independiente. No se autoriza RAM adicional ni se programa el controlador.

## Ensayo de los dos límites con EDGE

Este perfil usa el mismo kernel ARM64 con stub EFI de RANK. Mantener desactivado el ensayo de los 30 tramos. Las rutas del firmware y del medio son exclusivas de EDGE. Para reproducir en PC, definir las variables del apartado anterior y ejecutar lo siguiente desde la raíz del proyecto.

```sh
bash scripts/test_lk_inventory.sh "$CAPTURE/runtime.dtb"
bash scripts/test_ram_exclusions.sh
bash scripts/test_bds.sh
bash scripts/test_sd_read.sh
for relocate in 0 1; do
  QEMU_RANK_SWEEP=1 QEMU_EDGE_SWEEP=1 QEMU_RAM_GAP_RELOCATE="$relocate" \
    bash scripts/test_qemu_hardware.sh
done
NATIVE_SD_BOOT_LAB=1 NATIVE_SD_POWER_LAB=1 NATIVE_SD_FAST_READ_LAB=1 \
  NATIVE_EXTRA_MEMORY_LAB=1 NATIVE_OS_RAM_LAB=1 NATIVE_SD_ACPI_BOOT_LAB=1 \
  NATIVE_LINUX_RAM_LAB=1 NATIVE_LINUX_TAIL_LAB=1 NATIVE_LINUX_HIGH_LAB=1 \
  NATIVE_LINUX_RANK_LAB=1 NATIVE_LINUX_EDGE_LAB=1 bash scripts/build_native_firmware.sh
out=.build/native/sd-linux-edge-lab
sec="$EDK2_SOURCE/.build/OppoNative/RELEASE_GCC/AARCH64/OppoReno5LitePkg/Sec/OppoSec/DEBUG/OppoSec.dll"
aarch64-linux-gnu-objdump -d "$sec" > "$out/sec.dis"
python3 -B scripts/check_sec_stack.py "$out/sec.dis"
edge=$(NATIVE_LINUX_TAIL_LAB=1 NATIVE_LINUX_RAM_ACCOUNTING=1 \
  NATIVE_LINUX_HIGH_LAB=1 NATIVE_LINUX_RANK_LAB=1 NATIVE_LINUX_EDGE_LAB=1 \
  bash scripts/prepare_linux_ram_media.sh "$IMAGE")
for mem in 6400 7168; do
  for cpu in 2 8; do
    python3 -B scripts/test_linux_ram_screen.py "$edge" --tails --compare-edges --edge-media \
      --memory-mib "$mem" --smp "$cpu" --reserve-ssmr-mib 400 --fence-candidates
  done
done
python3 -B -m unittest discover -s scripts -p 'test_*.py'
```

En la pantalla de doce filas, `L` y `H` miden los KiB aptos para el SO en cada límite. `A` cuenta las páginas de recuperación ACPI del límite alto en KiB con atributos `0x9`. `X` sigue correspondiendo al hueco de 96 MiB. `D` es el tipo EFI de la última página del banco. La aplicación de la VM retiene esa página como tipo 8. Para validar un registro físico, `python3 -B scripts/linux_ram_accounting.py --edge` lee la transcripción de la entrada estándar y exige el tipo 0, la cobertura de los dos intervalos y el cierre de la cuenta frente al control RANK.

La [captura física de EDGE](HARDWARE_VALIDATION.md#dos-límites-medidos-en-el-cph2205) se puede comprobar a partir de los datos públicos. La última orden requiere además la captura privada de recovery descrita arriba.

```sh
screen=evidence/linux-edge-cph2205-2026-12-24.txt
python3 -B scripts/linux_ram_accounting.py --edge < "$screen"
python3 -B -m unittest discover -s scripts -p 'test_ram_budget.py'
python3 -B scripts/inspect_ram_budget.py "$CAPTURE" --edge-screen "$screen" | \
  diff -u evidence/ram-budget-edge-2026-12-24.json -
```

## Ensayo del espacio de la imagen con SLOT

Mantener los parámetros de EDGE para añadir un tramo de 36 MiB al espacio efectivo de la imagen. Definir `IMAGE` con el mismo kernel EFI de RANK. La primera orden requiere además los respaldos de fábrica (`BACKUPS`), la captura de la traza de recovery (`CAPTURE`), la captura mínima de recovery (`COMPACT`) y el registro privado de LK (`LK_LOG`). Las tres últimas variables contienen respectivamente dos directorios y una ruta de archivo. El resto del ensayo emplea las mismas dependencias que EDGE.

```sh
python3 -B scripts/inspect_kernel_slot.py "$BACKUPS" "$CAPTURE" "$COMPACT" "$LK_LOG" | \
  diff -u evidence/kernel-slot-2026-12-24.json -
bash scripts/test_lk_inventory.sh "$CAPTURE/runtime.dtb"
bash scripts/test_ram_exclusions.sh
bash scripts/test_bds.sh
bash scripts/test_sd_read.sh
for relocate in 0 1; do
  QEMU_RANK_SWEEP=1 QEMU_EDGE_SWEEP=1 QEMU_SLOT_SWEEP=1 QEMU_RAM_GAP_RELOCATE="$relocate" \
    bash scripts/test_qemu_hardware.sh
done
NATIVE_SD_BOOT_LAB=1 NATIVE_SD_POWER_LAB=1 NATIVE_SD_FAST_READ_LAB=1 \
  NATIVE_EXTRA_MEMORY_LAB=1 NATIVE_OS_RAM_LAB=1 NATIVE_SD_ACPI_BOOT_LAB=1 \
  NATIVE_LINUX_RAM_LAB=1 NATIVE_LINUX_TAIL_LAB=1 NATIVE_LINUX_HIGH_LAB=1 \
  NATIVE_LINUX_RANK_LAB=1 NATIVE_LINUX_EDGE_LAB=1 NATIVE_LINUX_SLOT_LAB=1 bash scripts/build_native_firmware.sh
out=.build/native/sd-linux-slot-lab
sec="$EDK2_SOURCE/.build/OppoNative/RELEASE_GCC/AARCH64/OppoReno5LitePkg/Sec/OppoSec/DEBUG/OppoSec.dll"
aarch64-linux-gnu-objdump -d "$sec" > "$out/sec.dis"
python3 -B scripts/check_sec_stack.py "$out/sec.dis"
slot=$(NATIVE_LINUX_TAIL_LAB=1 NATIVE_LINUX_RAM_ACCOUNTING=1 \
  NATIVE_LINUX_HIGH_LAB=1 NATIVE_LINUX_RANK_LAB=1 NATIVE_LINUX_EDGE_LAB=1 NATIVE_LINUX_SLOT_LAB=1 \
  bash scripts/prepare_linux_ram_media.sh "$IMAGE")
for mem in 6400 7168; do
  for cpu in 2 8; do
    python3 -B scripts/test_linux_ram_screen.py "$slot" --tails --compare-slot \
      --memory-mib "$mem" --smp "$cpu" --reserve-ssmr-mib 400 --fence-candidates
  done
done
python3 -B -m unittest discover -s scripts -p 'test_*.py'
```

El perfil produce un FD de 8 MiB, con 44 MiB efectivos en su encabezado, y el par `EFI/OPPO/SLOT/LINUX.EFI` e `INITRD.GZ`. La pantalla conserva los contadores de EDGE y añade `K` en la primera fila. Para validar la transcripción física, `python3 -B scripts/linux_ram_accounting.py --slot` lee doce filas de la entrada estándar y exige que `K` cubra los 36 864 KiB y que la última página de DRAMC siga reservada. La [evidencia de PC](HARDWARE_VALIDATION.md#espacio-de-la-imagen-en-pc) separa el barrido de memoria y los arranques de Linux.

Para repetir la [comparación física con EDGE](HARDWARE_VALIDATION.md#espacio-de-la-imagen-medido-en-el-cph2205) se pueden usar los archivos públicos. La última orden requiere la captura privada de recovery.

```sh
edge_screen=evidence/linux-edge-cph2205-2026-12-24.txt
slot_screen=evidence/linux-slot-cph2205-2026-12-24.txt
python3 -B scripts/linux_ram_accounting.py --slot < "$slot_screen"
python3 -B -m unittest discover -s scripts -p 'test_linux_slot.py'
python3 -B scripts/inspect_ram_budget.py "$CAPTURE" --edge-screen "$edge_screen" \
  --slot-screen "$slot_screen" | diff -u evidence/ram-budget-slot-2026-12-24.json -
```

## Desglose de tipos EFI con el mismo firmware SLOT

La opción `NATIVE_LINUX_TYPES_LAB=1` cambia únicamente el programa de medición del initramfs. Requiere el perfil SLOT completo. Mantiene el nombre `EFI/OPPO/SLOT`, la orden `ram-slot`, el kernel y la imagen de firmware. Guardar cada variante en el directorio independiente que devuelve el script. No sustituir los archivos de un ensayo previo.

```bash
python3 -B scripts/linux_map_types.py --check-layout "$CAPTURE/runtime.dtb"
bash scripts/test_lk_inventory.sh "$CAPTURE/runtime.dtb"
types=$(NATIVE_LINUX_TAIL_LAB=1 NATIVE_LINUX_RAM_ACCOUNTING=1 \
  NATIVE_LINUX_HIGH_LAB=1 NATIVE_LINUX_RANK_LAB=1 NATIVE_LINUX_EDGE_LAB=1 \
  NATIVE_LINUX_SLOT_LAB=1 NATIVE_LINUX_TYPES_LAB=1 \
  bash scripts/prepare_linux_ram_media.sh "$IMAGE")
for mem in 6400 7168; do
  for cpu in 2 8; do
    python3 -B scripts/test_linux_ram_screen.py "$types" --tails --compare-types \
      --memory-mib "$mem" --smp "$cpu" --reserve-ssmr-mib 400 --fence-candidates
  done
done
python3 -B -m unittest discover -s scripts -p 'test_*.py'
```

El generador produce la tabla de intervalos desde los límites de [SLOT](#ensayo-del-espacio-de-la-imagen-con-slot). La comprobación histórica requiere el FDT privado. Los demás pasos funcionan con la geometría pública y el entorno de SLOT. El lector comprueba las doce filas del framebuffer virtual y espera el reinicio de cada huésped. Para comprobar una futura transcripción física se puede ejecutar `python3 -B scripts/linux_map_types.py --phone < filas.txt`. No admite como evidencia de placa los controles de QEMU.

## Repetición de EDGE y SLOT con EDK2 en QEMU

Este ensayo funciona en la PC sin conectarse al OPPO. Usa el código de memoria de SEC y DXE, una descripción de LK sintética y el kernel de las [dos mediciones físicas](HARDWARE_VALIDATION.md#repetición-de-edge-y-slot-con-edk2-en-qemu). **Nunca empaquetar ni instalar los FD de esta prueba en un teléfono.** Solo sirven para la máquina virtual.

Se probó con EDK2 `b03a21a63e3bd001f52c527e5a57feddb53a690b` y sus BaseTools, GCC cruzado 14.2.0 con bibliotecas estáticas de ARM64, Python 3.13.5, QEMU AArch64 10.0.13, dtc 1.7.2, mtools 4.0.48, Bash, Git, tar y gzip. Conservar el repositorio y los directorios de compilación en el volumen de trabajo. Los tres commits que fija `prepare_ram_virt_media.sh` deben estar disponibles en Git local. El script extrae fuentes en directorios independientes sin cambiar la rama. Se necesita el `Image` EFI de Linux 6.12.117 ARM64 sin comprimir, SHA-256 `0c57da85c644612106cba32d3528151c73b752ad72eb0f20b898f677406e5e65`.

```bash
export EDK2_SOURCE="$PWD/third_party/edk2"
export EDK2_HEADERS="$EDK2_SOURCE"
export PYTHONDONTWRITEBYTECODE=1
bash scripts/test_lk_inventory.sh
python3 -m unittest discover -s scripts -p 'test_*.py'
python3 scripts/build_ram_virt.py edge
python3 scripts/build_ram_virt.py slot
media=$(bash scripts/prepare_ram_virt_media.sh "$IMAGE")
python3 scripts/run_ram_virt.py --edge "$media/edge" --slot "$media/slot" \
  --types "$media/types" > .build/ram-virt/replay.json
```

* `build_ram_virt.py` copia el paquete a un directorio temporal, comprueba que las sustituciones siguen siendo inequívocas y separa las salidas de EDK2. La entrada de prueba exige una marca de QEMU en `x1`. El constructor y el ejecutor comprueban las dos ramas iniciales, la comparación y la espera en caso de discrepancia. Esta marca evita confusiones, sin autenticar imágenes.
* `ram_virt_fixture.py` genera dos bancos, 14 registros libres, 23 propietarios, 16 reservas fijas y seis solicitudes dinámicas. Mantiene 236 KiB para el FDT redondeado y una página para el transporte. El FDT generado por QEMU sirve por separado para verificar la máquina virtual. No se necesita un FDT privado.
* `run_ram_virt.py` coteja las huellas del kernel y del inicio mínimo con la evidencia de cada versión. Solo usa un disco FAT sintético de 64 MiB. Carga sus dos archivos con verificación de lectura. El protocolo de bloques virtual rechaza escrituras. Se mantiene la ruta normal de apertura, comprobación del mapa, `LoadImage`, liberación y `StartImage`.
* Cada arranque termina tras leer doce filas desde el framebuffer virtual y observar `guest-reset` en QMP. La salida JSON contiene los resultados comprobados. Si falta un paso o cambia el perfil, el programa termina con error. Se puede ejecutar solo uno de los tres perfiles. Los recuentos de descriptores y la distribución entre cargador y memoria convencional pueden variar sin cambiar la suma.

El [verificador de intervalos](../scripts/ram_virt_checks.py) analiza las trazas temporales de la UART virtual. Compara también el total entregado a Linux con la última medición de DXE. Las pruebas unitarias incluyen registros repetidos y ausentes, una página fuera de los bancos, cambios de atributos, liberación prematura o incompleta y una alteración compensada de los contadores de Linux. El lector conserva la separación entre los resultados emulados y las [mediciones del teléfono](HARDWARE_VALIDATION.md#espacio-de-la-imagen-medido-en-el-cph2205).


## Contabilidad de Linux por página en QEMU

Requiere los dos FD de [la repetición de EDGE y SLOT](#repetición-de-edge-y-slot-con-edk2-en-qemu), la misma variable `IMAGE` y su entorno. Los tres arranques normales miden EDGE, SLOT y SLOT con el archivo de inicio completado con ceros hasta la siguiente página. Con `--trace`, otros dos arranques cotejan las mediciones con los avisos de `memblock` en la consola PL011 de QEMU. La traza se obtiene desde el principio del arranque. Aumentar el búfer del kernel modificaría el recuento.

```bash
python3 scripts/build_ram_virt.py --trace edge
python3 scripts/build_ram_virt.py --trace slot
python3 -B -m unittest discover -s scripts -p 'test_ram_pages.py'
python3 -B scripts/run_ram_pages.py --trace "$IMAGE" > .build/ram-virt/pages.json
```

El [inicio mínimo para QEMU](../scripts/qemu-hardware/virt-pages.c) se compila en un directorio temporal. Exige el kernel ARM64 indicado, páginas de 4 KiB y una MADT con ocho CPU y el distribuidor GIC de la máquina virtual. Consulta los metadatos de las páginas, sin leer su contenido. El proceso envía el informe al framebuffer virtual. El lector espera el reinicio generado por el invitado y conserva solo las cifras agregadas. No se crea una imagen de recovery. Los FD y el inicio mínimo de este ensayo son exclusivos de la máquina virtual.

El [analizador por página](../scripts/ram_page_accounting.py) exige los intervalos de EFI, `memblock`, las banderas de los 1 572 864 marcos y el total de Linux en el mismo arranque. El [verificador de asignaciones](../scripts/ram_virt_memblock.py) reconstruye la lista en bytes antes de redondear a páginas. Compara los mismos intervalos con el control sin traza y rechaza una reserva sin correspondencia, una liberación fuera de rango o un cambio de mapa. Los tamaños de las dos imágenes de inicio de QEMU pueden diferir de las que dieron las [fotos del equipo](HARDWARE_VALIDATION.md#espacio-de-la-imagen-medido-en-el-cph2205). Se comparan `MemTotal`, las páginas presentes y la memoria general de EFI. [Resultados y límites](HARDWARE_VALIDATION.md#contabilidad-de-linux-por-página-en-qemu)
### Comparación de los informes de firmware v1 y v2

```bash
python3 -B scripts/verify_ram_replays.py --verify
python3 -B scripts/verify_ram_replays.py --virt .build/ram-virt/replay.json \
  --pages .build/ram-virt/pages.json > .build/ram-virt/replays-v2.json
diff -u evidence/ram-replays-v2-2026-12-24.json .build/ram-virt/replays-v2.json
python3 -B -m unittest discover -s scripts -p 'test_ram_replays.py'
```

La primera orden reconstruye la [comparación de los 149 arranques](HARDWARE_VALIDATION.md#comparación-del-firmware-en-149-arranques) con los archivos del repositorio. Las dos siguientes incorporan los ocho arranques de las secciones de EDGE, SLOT y contabilidad por página. Los otros tres informes de AUDIT se leen de `evidence/`. Para recalcular cada huella JSON se ordenan las claves, se emplean separadores sin espacios, texto ASCII escapado y se omite el salto de línea final.

## Auditoría de SLOT entre DXE y Linux

AUDIT conserva los intervalos de SLOT. El [comprobador de DXE](../OppoReno5LitePkg/Drivers/OppoBdsDxe/RamAudit.c) y el [lector de Linux](../scripts/qemu-hardware/linux-audit.c) contrastan el mismo arranque. Hacen falta los requisitos de [SLOT](#ensayo-del-espacio-de-la-imagen-con-slot) y de [la repetición en QEMU](#repetición-de-edge-y-slot-con-edk2-en-qemu), incluido `IMAGE`. La opción TYPES corresponde al inicio mínimo. En el firmware se activa AUDIT sobre SLOT.

```bash
bash scripts/test_bds.sh
bash scripts/test_sd_read.sh
bash scripts/test_ram_audit.sh
python3 -B -m unittest discover -s scripts -p 'test_*.py'
audit=$(NATIVE_LINUX_TAIL_LAB=1 NATIVE_LINUX_RAM_ACCOUNTING=1 \
  NATIVE_LINUX_HIGH_LAB=1 NATIVE_LINUX_RANK_LAB=1 NATIVE_LINUX_EDGE_LAB=1 \
  NATIVE_LINUX_SLOT_LAB=1 NATIVE_LINUX_TYPES_LAB=1 NATIVE_LINUX_AUDIT_LAB=1 \
  bash scripts/prepare_linux_ram_media.sh "$IMAGE")
python3 -B scripts/build_ram_virt.py audit
python3 -B scripts/linux_ram_audit.py --qemu "$audit" > .build/ram-virt/audit.json
```

El último paso compara las doce filas con las cinco capturas de la UART virtual y espera el reinicio del invitado. El soporte de prueba contiene solo `EFI/OPPO/AUDIT/LINUX.EFI` e `INITRD.GZ` en la misma carpeta. Solo la máquina virtual usa el disco FAT sintético de 64 MiB. El FD con sufijo `-qemu-only.fd` es exclusivo de la PC.

Para comprobar por separado el FD nativo y su pila de SEC se usan estas órdenes en la PC.

```bash
NATIVE_SD_BOOT_LAB=1 NATIVE_SD_POWER_LAB=1 NATIVE_SD_FAST_READ_LAB=1 \
  NATIVE_EXTRA_MEMORY_LAB=1 NATIVE_OS_RAM_LAB=1 NATIVE_SD_ACPI_BOOT_LAB=1 \
  NATIVE_LINUX_RAM_LAB=1 NATIVE_LINUX_TAIL_LAB=1 NATIVE_LINUX_HIGH_LAB=1 \
  NATIVE_LINUX_RANK_LAB=1 NATIVE_LINUX_EDGE_LAB=1 NATIVE_LINUX_SLOT_LAB=1 \
  NATIVE_LINUX_AUDIT_LAB=1 bash scripts/build_native_firmware.sh
out=.build/native/sd-linux-audit-lab
sec="$EDK2_SOURCE/.build/OppoNative/RELEASE_GCC/AARCH64/OppoReno5LitePkg/Sec/OppoSec/DEBUG/OppoSec.dll"
aarch64-linux-gnu-objdump -d "$sec" > "$out/sec.dis"
python3 -B scripts/check_sec_stack.py "$out/sec.dis"
PYTHONPATH=scripts python3 -B - "$out/OPPONATIVE.fd" <<'PY'
from pathlib import Path
import sys
from inspect_native_firmware import require_native_lab
r = require_native_lab(Path(sys.argv[1]).read_bytes())
if not r['sd_linux_audit_lab'] or r['sd_linux_slot_lab']:
    raise SystemExit('Incorrect profile')
print(r['fd_sha256'])
PY
```

El inspector exige las instrucciones de entrada nativas de SEC antes de admitir una imagen. El manifiesto de AUDIT es incompatible con el de SLOT. Estos controles distinguen perfiles, sin autenticar imágenes. Las órdenes anteriores terminan en la PC. Para revisar una captura física de un ensayo coordinado, transcribir exactamente las doce filas a un archivo de texto y ejecutar `python3 -B scripts/linux_ram_audit.py --screen < evidence/linux-audit-cph2205-2026-12-25.txt`. Una transcripción válida comprueba relaciones numéricas. Para acreditar el origen se necesita la observación de la placa. [Resultados y limitaciones](HARDWARE_VALIDATION.md#auditoría-de-slot-entre-dxe-y-linux)

### El firmware nativo de AUDIT en QEMU

El [constructor](../scripts/build_ram_machine.py) prepara una copia de trabajo de QEMU en una carpeta nueva. Requiere el [archivo fuente de Debian 10.0.13+ds](https://deb.debian.org/debian/pool/main/q/qemu/qemu_10.0.13+ds.orig.tar.xz) con SHA-256 `6a0888e806c2ffc0c5f0733e974f9aea55491950d3c47c98669c8b236dde59ae`. Comprueba el archivo y los tres originales que modifica. La compilación desactiva descargas y la instalación de firmware adicional. Se probó en Debian con Python 3.13.5, `venv`, Meson 1.7, Ninja, GCC, `pkg-config`, GLib y libfdt de desarrollo. Para la reproducción se usaron también el compilador cruzado ARM64, `dtc` 1.7.2 y mtools 4.0.48. Se necesitan más de 6 GiB y 128 MiB libres en `/dev/shm` durante la traza, además de RAM para el host y espacio para las fuentes.

Partir de la carpeta `"$audit"` y la imagen nativa del [apartado anterior](#auditoría-de-slot-entre-dxe-y-linux). Definir `TOOLS` como carpeta local de herramientas en el volumen de trabajo y `EDK2_HEADERS` como la raíz de EDK2. El destino `"$TOOLS/ram-machine"` debe ser nuevo. Todos los pasos se ejecutan en la PC.

```bash
bash scripts/test_ram_fixture.sh
python3 -B -m unittest discover -s scripts -p 'test_ram_*.py'
lab="$TOOLS/ram-machine"
python3 -B scripts/build_ram_machine.py "$TOOLS/qemu_10.0.13+ds.orig.tar.xz" "$lab" -j 6
vm="$lab/build/qemu-system-aarch64"
header="$lab/qemu-10.0.13/include/qemu/qemu-plugin.h"
native=.build/native/sd-linux-audit-lab/OPPONATIVE.fd
python3 -B scripts/run_ram_machine.py "$vm" "$native" "$audit" "$header" > "$lab/native.json"
python3 -B scripts/run_ram_layouts.py "$vm" "$native" "$audit" "$header" > "$lab/layouts.json"
```

El [ejecutor](../scripts/run_ram_machine.py) verifica la imagen nativa, el kernel, el inicio mínimo y la cabecera de plugins. Comprueba la descripción de la máquina emitida por QEMU por separado del árbol sintético de LK. Monta el ensayo en un directorio temporal privado, sin tarjeta física. Lee el framebuffer por QMP, compara los dos arranques de Linux y espera seis reinicios de control. El [segundo ejecutor](../scripts/run_ram_layouts.py) trata el formato y el inicio del volumen como dos variables independientes. Ambos usan TCG de un hilo y discos virtuales desechables. Los contadores de instrucciones pueden cambiar con la planificación del invitado. [Resultados, comparación con el OPPO y límites](HARDWARE_VALIDATION.md#el-firmware-nativo-de-audit-en-qemu)

### Prueba de memoria de Linux con BANK

BANK usa el FD nativo de AUDIT v2 sin modificarlo. Solo cambia `INITRD.GZ`. Se conserva la ruta `EFI/OPPO/AUDIT` y el kernel ARM64 de la prueba de referencia. El [constructor](../scripts/prepare_linux_ram_media.sh) rechaza otro kernel para este perfil. Los siguientes pasos son solo para la PC. Parten de `IMAGE`, `vm`, `native`, `header` y `lab` del [ensayo nativo en QEMU](#el-firmware-nativo-de-audit-en-qemu).

```bash
bash scripts/test_linux_bank.sh
python3 -B -m unittest discover -s scripts -p 'test_ram_banks.py'
bank=$(NATIVE_LINUX_TAIL_LAB=1 NATIVE_LINUX_RAM_ACCOUNTING=1 \
  NATIVE_LINUX_HIGH_LAB=1 NATIVE_LINUX_RANK_LAB=1 NATIVE_LINUX_EDGE_LAB=1 \
  NATIVE_LINUX_SLOT_LAB=1 NATIVE_LINUX_TYPES_LAB=1 NATIVE_LINUX_AUDIT_LAB=1 \
  NATIVE_LINUX_BANK_LAB=1 bash scripts/prepare_linux_ram_media.sh "$IMAGE")
python3 -B scripts/run_ram_banks.py "$vm" "$native" "$bank" "$header" > "$lab/bank.json"
```

El [ejecutor](../scripts/run_ram_banks.py) obtiene las dos etiquetas de ensamblador del ejecutable estático que va en el archivo de inicio. Comprueba los accesos del invitado en un primer arranque y repite sin plugins en el segundo. El mapa EFI aceptado se contrasta con el de AUDIT. Las pruebas en el host usan descriptores y lecturas de `proc` sintéticos. Las funciones de escritura de la prueba de host abortan si se invocan.

Para validar una transcripción de las doce filas se puede ejecutar `python3 -B scripts/linux_ram_banks.py < pantalla.txt`. La salida contiene sumas y comprobaciones de consistencia. Ni el [lector](../scripts/linux_ram_banks.py) ni una foto aislada identifican el binario ejecutado. Para eso se conserva el registro de la sesión junto con las huellas de los tres archivos. [Cómo leer BANK](HARDWARE_VALIDATION.md#memoria-de-linux-bajo-carga-con-bank)

La [medición física](HARDWARE_VALIDATION.md#bank-en-el-cph2205) se puede comprobar en la PC sin conectar el teléfono. La prueba `test_physical_bank` también contrasta el resultado con el de AUDIT y con el ensayo instrumentado de QEMU.

```bash
python3 -B scripts/linux_ram_banks.py < evidence/linux-banks-cph2205-2026-12-25.txt
```

### Orden del directorio en FAT16

Preparar `vm`, `native`, `audit`, `bank`, `header` y `lab` siguiendo los dos apartados anteriores. El [ejecutor](../scripts/run_ram_order.py) construye cada disco en una carpeta temporal, verifica las dos copias de la FAT y vuelve a leer los archivos con `mtype`. Las dos variantes comparten los mismos archivos vacíos. El único cambio entre ellas es la posición de la entrada `EFI`. El ejecutor comprueba cuatro arranques de AUDIT y dos de BANK, todos en la PC y sin usar una tarjeta física.

```bash
python3 -B -m unittest discover -s scripts -p 'test_ram_order.py'
python3 -B scripts/run_ram_order.py "$vm" "$native" "$audit" "$bank" "$header" > "$lab/order.json"
```

El observador reconoce tres posiciones concretas de la imagen EFI en los ensayos de UART y del FD nativo. El [análisis independiente](../scripts/ram_exit_efi.py) compara la reserva de código, la alineación de la cabecera PE, el destino de la primera instrucción de salto de la imagen ARM64 y el contador de programa observado. [Resultados y comparación con el OPPO](HARDWARE_VALIDATION.md#el-orden-del-directorio-y-la-posición-del-kernel)

### Posición del kernel y memoria retenida con PLACE

Para QEMU, preparar las mismas variables que en [BANK](#prueba-de-memoria-de-linux-con-bank). PLACE mantiene el FD y el kernel de AUDIT v2. El constructor genera dos tablas de referencia con los intervalos de [ORDER](../evidence/ram-order-2026-12-25.json). Primero vuelve a calcular las dos huellas de cada mapa sintético. El perfil requiere AUDIT y rechaza la carga de BANK en el mismo inicio.

```bash
bash scripts/test_linux_place.sh
python3 -B -m unittest discover -s scripts -p 'test_linux_place.py'
place=$(NATIVE_LINUX_TAIL_LAB=1 NATIVE_LINUX_RAM_ACCOUNTING=1 \
  NATIVE_LINUX_HIGH_LAB=1 NATIVE_LINUX_RANK_LAB=1 NATIVE_LINUX_EDGE_LAB=1 \
  NATIVE_LINUX_SLOT_LAB=1 NATIVE_LINUX_TYPES_LAB=1 NATIVE_LINUX_AUDIT_LAB=1 \
  NATIVE_LINUX_PLACE_LAB=1 bash scripts/prepare_linux_ram_media.sh "$IMAGE")
python3 -B scripts/run_ram_place.py "$vm" "$native" "$place" "$header" > "$lab/place.json"
```

El [ejecutor de PC](../scripts/run_ram_place.py) contrasta el panel de Linux con la traza de TCG y repite ambos órdenes de la raíz sin observador. Exige la misma posición física de cada descriptor y la misma transferencia de control que en ORDER para ese orden del directorio. El [lector de pantalla](../scripts/linux_ram_place.py) acepta doce filas mediante `python3 -B scripts/linux_ram_place.py < pantalla.txt`. Informa por separado de una coincidencia completa, una permutación o una coincidencia parcial. Conservar las doce filas y los comprobantes de la sesión para distinguir la medición y los archivos ejecutados. [Interpretación del panel y resultados](HARDWARE_VALIDATION.md#posición-del-kernel-y-memoria-retenida-con-place)

Para revisar la [medición física de PLACE](HARDWARE_VALIDATION.md#place-en-el-cph2205) desde la raíz del repositorio, basta con el registro de texto y las referencias de ORDER. El segundo comando contrasta el resultado con los informes de PLACE, AUDIT y BANK.

```sh
python3 -B scripts/linux_ram_place.py < evidence/linux-place-cph2205-2026-12-25.txt
python3 -B -m unittest discover -s scripts -p test_linux_place.py
```

### Comparación de PLACE con 288 y 512 identificadores

Partir del [entorno nativo de QEMU](#el-firmware-nativo-de-audit-en-qemu) y de los dos archivos de [PLACE](#posición-del-kernel-y-memoria-retenida-con-place). Conservar el ejecutable de 288 identificadores. La opción `--phone-intids` del constructor genera en otra carpeta la variante con 480 interrupciones periféricas y 32 privadas. Solo cambia el número de identificadores estándar. Las dos compilaciones usan el mismo archivo fuente y la misma cabecera de plugins.

```bash
ids="$TOOLS/qemu-intids"
python3 -B scripts/build_ram_machine.py "$TOOLS/qemu_10.0.13+ds.orig.tar.xz" "$ids" --phone-intids -j 6
vm512="$ids/build/qemu-system-aarch64"
python3 -B scripts/run_ram_intids.py "$vm" "$vm512" "$native" "$place" "$header" > "$lab/intids.json"
python3 -B -m unittest discover -s scripts -p 'test_ram_intids.py'
```

El [ejecutor](../scripts/run_ram_intids.py) arranca cuatro combinaciones con y sin observadores. En las cuatro, los mismos 27 archivos vacíos rodean a `EFI`. Cambia su posición dentro del segundo sector del directorio. El [observador de registros](../scripts/qemu-hardware/ram-intid-watch.c) comprueba las instrucciones en el FD de AUDIT v2. Lee en TCG la consulta del distribuidor y la reserva de la tabla de manejadores. No escribe en la VM. Los desplazamientos y las instrucciones dependen de este FD. El [verificador](../scripts/ram_intid_checks.py) reconstruye las filas desde el control `last` de ORDER, aplica los cambios y conserva tantas entradas como indique el mapa final. Comprueba ambas huellas antes de comparar los paneles con la placa. [Mediciones y alcance](HARDWARE_VALIDATION.md#por-qué-cambia-una-página-antes-del-barrido)

### Comparación de EFI y Linux página por página con MATCH

Preparar los dos ejecutables de [PLACE con 288 y 512 identificadores](#comparación-de-place-con-288-y-512-identificadores). MATCH requiere ese mismo FD de AUDIT v2 y el kernel de PLACE con `debugfs` y las regiones de `memblock` disponibles. La opción del constructor solo afecta al initrd de este perfil.

```bash
bash scripts/test_linux_match.sh
python3 -B -m unittest discover -s scripts -p 'test_linux_match.py'
match=$(NATIVE_LINUX_TAIL_LAB=1 NATIVE_LINUX_RAM_ACCOUNTING=1 \
  NATIVE_LINUX_HIGH_LAB=1 NATIVE_LINUX_RANK_LAB=1 NATIVE_LINUX_EDGE_LAB=1 \
  NATIVE_LINUX_SLOT_LAB=1 NATIVE_LINUX_TYPES_LAB=1 NATIVE_LINUX_AUDIT_LAB=1 \
  NATIVE_LINUX_PLACE_LAB=1 NATIVE_LINUX_MATCH_LAB=1 \
  bash scripts/prepare_linux_ram_media.sh "$IMAGE")
python3 -B scripts/run_ram_match.py "$vm" "$vm512" "$native" "$match" "$header" > "$lab/match.json"
```

El [generador de referencia y lector de pantalla](../scripts/linux_ram_match.py) reconstruye el mapa `512-16` de PLACE. Emite la tabla con `--emit` y añade ceros al final del initrd con `--align`. El [ejecutor](../scripts/run_ram_match.py) realiza cuatro pares de arranques. El control de un byte menos solo existe en el volumen FAT16 sintético. Para comprobar las doce filas de un panel, ejecutar `python3 -B scripts/linux_ram_match.py < pantalla.txt`. El [análisis de las páginas](HARDWARE_VALIDATION.md#el-mapa-de-efi-y-las-páginas-de-linux-con-match) distingue una permutación de una coincidencia en orden.

### Páginas por dirección en MATCH

Usar los [dos ejecutables y el medio de MATCH](#comparación-de-efi-y-linux-página-por-página-con-match). Los cuatro arranques leen el mismo initrd y aplican el mismo control de longitud. El [observador de TCG](../scripts/qemu-hardware/ram-region-watch.c) se utiliza por separado del seguimiento de firmware. Solo inspecciona registros en tres instrucciones del programa `init` de prueba. La huella del initrd, las instrucciones, el número de página siguiente y la lectura de los dos cursores se comprueban antes de aceptar los resultados.

```bash
python3 -B scripts/run_ram_regions.py "$vm" "$vm512" "$native" "$match" "$header" > "$lab/regions.json"
cmp "$lab/regions.json" evidence/ram-regions-2026-12-25.json
```

Para [verificar el cruce](HARDWARE_VALIDATION.md#páginas-que-coinciden-por-dirección) sin QEMU, sin archivos privados y sin conectar un teléfono, usar las dos órdenes siguientes.

```bash
python3 -B scripts/ram_region_checks.py --verify
python3 -B -m unittest discover -s scripts -p 'test_ram_regions.py'
```

### Accesos de AUDIT en QEMU

Después de construir la imagen virtual y la carpeta `"$audit"` del apartado anterior, se pueden observar las transacciones de datos de la CPU emulada. Se requieren QEMU 10.0.13 con plugins, GCC del host, `pkg-config`, los encabezados de GLib y la [cabecera original de QEMU 10.0.13](https://raw.githubusercontent.com/qemu/qemu/v10.0.13/include/qemu/qemu-plugin.h). El ejecutor comprueba su SHA-256 antes de compilar. No se incluye esa dependencia en el repositorio.

```bash
curl -fsSL 'https://raw.githubusercontent.com/qemu/qemu/v10.0.13/include/qemu/qemu-plugin.h' \
  -o .build/ram-virt/qemu-plugin.h
python3 -B scripts/run_ram_watch.py "$audit" .build/ram-virt/qemu-plugin.h \
  > .build/ram-virt/observed.json
python3 -B -m unittest discover -s scripts -p 'test_ram_watch.py'
```

El [ejecutor](../scripts/run_ram_watch.py) acepta las cuatro huellas de [AUDIT v2 virtual](../evidence/linux-ram-audit-v2-2026-12-24.json) y exige TCG con un solo hilo. El [observador](../scripts/qemu-hardware/ram-watch.c) se compila en una carpeta temporal y sólo se carga en QEMU. Los datos de prueba de las etiquetas se generan sobre la entrega sintética. El [verificador](../scripts/ram_watch_checks.py) contrasta cada intervalo con el mapa previsto y las cinco etapas con la consola. El arranque válido debe producir los mismos contadores de Linux y todos los casos deben terminar en un reinicio solicitado por el invitado. Se rechazan los cierres por tiempo agotado. [Mediciones y alcance](HARDWARE_VALIDATION.md#accesos-de-datos-observados-en-qemu)

### Tablas de traducción en EL1 y EL2

Una vez preparado AUDIT v2 para QEMU, la [prueba de las tablas](../scripts/run_ram_tables.py) arranca dos veces el mismo firmware virtual. Se requieren las herramientas del observador de TCG, el compilador cruzado de GNU y al menos 6 GiB más 32 MiB disponibles en `/dev/shm`. El [archivo temporal de respaldo](https://qemu-project.gitlab.io/qemu/system/invocation.html) contiene únicamente la RAM del invitado y el ejecutor lo retira al terminar cada arranque.

```bash
python3 -B scripts/run_ram_tables.py "$audit" .build/ram-virt/qemu-plugin.h \
  > .build/ram-virt/tables.json
python3 -B -m unittest discover -s scripts -p 'test_ram_tables.py'
```

El [código de entrada de EL1](../scripts/qemu-hardware/virt-el1.S) solo se carga en la máquina virtual. La otra ejecución conserva la entrada habitual en EL2. El [complemento de QEMU](../scripts/qemu-hardware/ram-table-watch.c) lee los registros del núcleo de arranque al comienzo y al final de cada punto de control de DXE. Copia solo las páginas de tablas alcanzables desde la raíz activa mediante lecturas físicas del archivo de RAM. El [verificador](../scripts/ram_table_checks.py) reconstruye los intervalos, comprueba los atributos y compara los dos arranques. El número de escrituras de la CPU puede variar. [Mediciones y alcance](HARDWARE_VALIDATION.md#tablas-de-traducción-en-el1-y-el2)

### Entrega del mapa de EFI a Linux

Con el mismo entorno, medio AUDIT v2 y espacio temporal de la prueba de tablas, el [ejecutor](../scripts/run_ram_exit.py) sigue al cargador EFI de Linux en EL1 y EL2. Compara las huellas del firmware, el kernel, el archivo de inicio, el árbol virtual y la entrada en EL1 con la prueba anterior. El [observador](../scripts/qemu-hardware/ram-exit-watch.c) reconoce las instrucciones de esta compilación concreta. Al cambiar un binario hay que revisar las direcciones y repetir la validación.

```bash
python3 -B scripts/run_ram_exit.py "$audit" .build/ram-virt/qemu-plugin.h \
  > .build/ram-virt/exit.json
python3 -B -m unittest discover -s scripts -p 'test_ram_exit.py'
```

El [lector de la traza](../scripts/ram_exit_checks.py) asocia cada entrada a un servicio con su retorno. El [análisis de EFI](../scripts/ram_exit_efi.py) comprueba los intervalos físicos de las asignaciones, las sumas de control de las tablas, la copia del kernel y los punteros de `/chosen`. Solo se publica el resumen. Las capturas binarias de la RAM virtual se retiran al terminar. [Resultados y límites](HARDWARE_VALIDATION.md#entrega-del-mapa-de-efi-a-linux)

### Reutilización de memoria tras la salida de EFI

Preparar los dos FD y el entorno de la [prueba de páginas del proceso](#orden-de-las-páginas-de-un-proceso-en-qemu) y la entrada EL1 de la [prueba de tablas](#tablas-de-traducción-en-el1-y-el2). Usar el mismo kernel `IMAGE` y la cabecera de complementos de QEMU. Se necesitan más de 6 GiB libres en `/dev/shm` para la memoria y el registro temporal.

```bash
python3 -B scripts/run_ram_reuse.py "$IMAGE" .build/ram-virt/qemu-plugin.h \
  > .build/ram-virt/reuse.json
python3 -B -m unittest discover -s scripts -p 'test_ram_reuse.py'
```

El [ejecutor](../scripts/run_ram_reuse.py) combina los tres observadores de tablas, salida de EFI y carga en cada arranque. El [análisis](../scripts/ram_reuse_checks.py) reconstruye la vida de cada página dentro de la misma máquina virtual. La referencia de la salida de EFI fija el mapa de 98 descriptores. La prueba del proceso fija las huellas y el tamaño del archivo de inicio que lleva esa carga. El programa rechaza un cambio de mapa, de atributos de la MMU o de reservas del kernel entre niveles. Las asignaciones del proceso pueden variar. [Resultados](HARDWARE_VALIDATION.md#reutilización-de-memoria-tras-la-salida-de-efi)

### Nombre del firmware en QEMU

El comprobador de AUDIT admite v2 con el nombre del proyecto en el módulo BDS. Para observar la lectura que hace Linux, usar la misma cabecera de QEMU que en el ensayo de accesos.

```bash
python3 -B scripts/run_ram_vendor.py "$audit" .build/ram-virt/qemu-plugin.h \
  > .build/ram-virt/vendor.json
python3 -B -m unittest discover -s scripts -p 'test_ram_vendor.py'
```

El argumento opcional `--prior` admite exclusivamente la huella del control anterior para reproducir la comparación. Si no se conservó ese FD virtual, se puede compilar desde otra copia del árbol en [la revisión previa](https://github.com/h0nda1337/oppo-reno5-lite-cph2205-edk2-uefi/commit/bd5072c31e22392f5a4b1f5a1841b8ef72d39b44) con `python3 -B scripts/build_ram_virt.py audit`. Conservar la dependencia EDK2 fijada y ejecutar los dos procesos de compilación por separado. Desde la revisión actual, con `prior` apuntando al archivo virtual anterior, ejecutar la comparación.

```bash
python3 -B scripts/run_ram_vendor.py "$audit" .build/ram-virt/qemu-plugin.h \
  --prior "$prior" > .build/ram-virt/vendor-pair.json
```

Se esperan una sola lectura en cero en el control histórico y 21 unidades UTF-16 en datos de runtime en la versión v2. La lista de páginas visitadas puede cambiar entre ejecuciones. [Mediciones y límites](HARDWARE_VALIDATION.md#nombre-del-firmware-durante-el-arranque-de-linux)

### Comprobación final de los cinco intervalos

En la misma carpeta de trabajo, con `EDK2_SOURCE` y la cabecera de QEMU anteriores, se puede comprobar qué ocurre si cambia una palabra después de `LoadImage`.

```bash
python3 -B scripts/run_ram_late.py "$audit" .build/ram-virt/qemu-plugin.h \
  > .build/ram-virt/late.json
```

El [ejecutor](../scripts/run_ram_late.py) crea una copia temporal para QEMU y compila en `.build/OppoRamVirtLate` dentro del árbol de EDK2. El [cambio de prueba](../scripts/qemu-hardware/RamVirtLate.h) sólo existe en esa copia. Un selector al final del disco FAT virtual elige el control o uno de diez extremos predefinidos. Se comprueban las huellas de ambos archivos de arranque antes y después de la serie. No se crea una imagen Android ni se usa una tarjeta física. [Resultados](HARDWARE_VALIDATION.md#cambios-después-de-loadimage)

### Asignación de 3,5 GiB en QEMU

Usar el FD virtual de AUDIT v2 compilado arriba, la misma cabecera de QEMU 10.0.13 y el mismo `IMAGE` ARM64 de Debian. Se necesitan espacio para un invitado de 6 GiB, GCC y binutils para AArch64, libc estática para el invitado y `qemu-aarch64` además de `qemu-system-aarch64`.

```bash
python3 -B -m unittest discover -s scripts -p 'test_ram_load.py'
for i in 1 2 3; do
  python3 -B scripts/run_ram_load.py "$IMAGE" .build/ram-virt/qemu-plugin.h \
    > ".build/ram-virt/load-$i.json" || exit 1
done
```

El [ejecutor](../scripts/run_ram_load.py) ensaya los bucles del invitado con 6 146 cambios de un bit antes de crear el archivo de inicio temporal. Obtiene de ese ELF las direcciones de las dos instrucciones que se observan en TCG. La ejecución requiere al menos 256 MiB de margen sobre los 3,5 GiB antes de reservar y una correspondencia estable entre dirección virtual y física durante las cuatro pasadas. El proceso de prueba se limita a la máquina simulada. No se prepara un recovery ni un medio físico.

Para comparar repeticiones, comprobar primero que coincidan las cuatro huellas de `inputs` y las huellas del observador y de la cabecera. Las listas libres y los intervalos que elija Linux pueden variar en cada arranque. [Resultados y límites](HARDWARE_VALIDATION.md#asignación-de-35-gib-tras-el-arranque)

### Orden de las páginas de un proceso en QEMU

Después de compilar AUDIT v2 virtual, preparar además su variante con la consola PL011 de QEMU. Usar el kernel y la cabecera de la [prueba de asignación](#asignación-de-35-gib-en-qemu).

```bash
python3 -B scripts/build_ram_virt.py audit --trace
python3 -B scripts/run_ram_pfns.py "$IMAGE" .build/ram-virt/qemu-plugin.h \
  > .build/ram-virt/pfns.json
python3 -B -m unittest discover -s scripts -p 'test_ram_pfns.py'
```

El [ejecutor](../scripts/run_ram_pfns.py) exige las huellas de ambos FD virtuales. El control y la repetición instrumentada deben usar los mismos archivos de Linux y el mismo árbol de entrega. Se rechaza la comparación si cambia la geometría de las páginas gestionadas, de las reservas tempranas o de los intervalos EFI comprobados. El trazado de llamadas se calcula con el segundo arranque. Las dos asignaciones de proceso son independientes y pueden recibir páginas diferentes.

El programa de inicio sólo lee los metadatos de su propia asignación y los indicadores de las páginas en el invitado. La cobertura de las instrucciones de escritura y lectura se obtiene por separado desde TCG. Se eliminan los registros intermedios al cerrar la carpeta temporal de cada ejecución. Se conservan las cantidades agregadas. [Recuentos y límites](HARDWARE_VALIDATION.md#orden-y-uso-de-las-páginas-en-linux)

## Presupuesto de RAM con Linux directo

Se necesitan el mismo `IMAGE` de Debian ARM64, `qemu-system-aarch64`, `fdtput`, las herramientas cruzadas de GNU y la biblioteca C estática. El ejecutor trabaja sin disco, red ni teléfono. La opción `--jobs 2` ejecuta hasta dos invitados a la vez. Se puede omitir para ejecutarlos en serie.

```bash
mkdir -p .build/ram-virt
python3 -B scripts/run_ram_budget.py "$IMAGE" --jobs 2 > .build/ram-virt/budget.json
python3 -B -m unittest discover -s scripts -p 'test_ram_budget_model.py'
cmp .build/ram-virt/budget.json evidence/ram-budget-model-2026-12-24.json
```

La comparación binaria exige el mismo entorno de compilación y la misma versión de QEMU. Primero se valida la huella del kernel de SLOT. Después, el [cargador de QEMU](https://qemu-project.gitlab.io/qemu/system/generic-loader.html) coloca una [entrada propia](../scripts/qemu-hardware/virt-budget.S) de 48 bytes, el árbol, el archivo de inicio y el kernel en memoria virtual. Se respeta el [protocolo de entrada de Linux ARM64](https://docs.kernel.org/6.12/arch/arm64/booting.html). Se comprueba el árbol completo después de modificar sus propiedades. El proceso inicial exige la máquina `linux,dummy-virt`, una marca del ensayo, páginas de 4 KiB y la versión indicada del kernel.

El [generador](../scripts/ram_budget_shapes.py) construye 18 geometrías o políticas a partir de los intervalos publicados. El [verificador](../scripts/ram_budget_checks.py) compara las regiones de `memblock` con los estados de las 1 572 864 páginas, exige las reservas CMA solicitadas o el rechazo previsto y compara cada cambio entre TAIL y SLOT con las cinco transcripciones físicas. Cada ejecución debe terminar con un reinicio del invitado observado por QMP. [Resultados y límites](HARDWARE_VALIDATION.md#presupuesto-de-ram-con-linux-directo)

## Umbral de 4 GiB en RAM baja

El [ensayo](HARDWARE_VALIDATION.md#el-umbral-de-4-gib-en-ram-baja) usa el entorno de [Linux directo](#presupuesto-de-ram-con-linux-directo) y el de [SLOT virtual](#repetición-de-edge-y-slot-con-edk2-en-qemu), incluidos `dtc`, `mtools`, `EDK2_HEADERS` y `EDK2_SOURCE`. El primer comando solo comprueba la aritmética del registro público con Python. Las demás órdenes reproducen las pruebas en la PC.

```bash
python3 -B scripts/run_ram_low_windows.py --verify
python3 -B -m unittest discover -s scripts -p 'test_ram_low_windows.py'
bash scripts/test_virt_low_windows.sh
python3 -B scripts/build_ram_virt.py slot --low-windows
python3 -B scripts/run_ram_low_windows.py "$IMAGE" --jobs 2 > .build/ram-virt/low-windows/result.json
```

El [selector C](../scripts/qemu-hardware/RamVirtLow.h) se copia exclusivamente en una compilación desechable del perfil virtual SLOT. El FD y los archivos intermedios se mantienen separados. La entrada exige la marca de QEMU en `x1`. El árbol sintético selecciona un índice y una cantidad dentro de una tabla fija. El control sin etiqueta debe rechazarse. El firmware de esta prueba es exclusivo de la máquina virtual.

El [ejecutor](../scripts/run_ram_low_windows.py) comprueba cada matriz contra su control, exige los mismos archivos de Linux en cada serie y observa el reinicio del invitado por QMP. La huella del FD puede cambiar al recompilar. Una sola huella debe cubrir los 31 intentos por EFI de la misma serie. Los mapas completos, trazas y archivos de arranque permanecen fuera de Git.

## Franjas con una página excluida

Para revisar las [cuentas publicadas](HARDWARE_VALIDATION.md#dieciocho-páginas-excluidas-en-qemu) basta con Python y los archivos del repositorio. El último comando de este bloque ejecuta las pruebas de selectores, límites, contadores y controles negativos.

```bash
python3 -B scripts/inspect_low_recovery.py --verify
python3 -B scripts/run_ram_low_guards.py --verify
python3 -B scripts/run_ram_guard_watch.py --verify
python3 -B -m unittest discover -s scripts -p 'test_ram_low_guards.py'
```

Para repetir los arranques se necesita el FD de control del [ensayo anterior](#umbral-de-4-gib-en-ram-baja), su `IMAGE` y el entorno del [observador TCG](#accesos-de-audit-en-qemu). Los tres FD adicionales solo funcionan en la máquina virtual. Se usan directorios distintos y un árbol sintético idéntico. El observador compara sus entradas con las del ensayo local para admitir una recompilación con una huella distinta y detectar cualquier cambio entre ambos ensayos.

```bash
bash scripts/test_virt_low_windows.sh
python3 -B scripts/build_ram_virt.py slot --low-guards
out=.build/ram-virt/guard-all
python3 -B scripts/run_ram_low_guards.py "$IMAGE" --jobs 2 > "$out/controls.json"
python3 -B scripts/run_ram_guard_watch.py "$IMAGE" .build/ram-virt/qemu-plugin.h \
  --comparison "$out/controls.json" > "$out/watch.json"
```

Con `python3 -B scripts/inspect_low_recovery.py --capture "$CAPTURE"` se contrasta la captura privada del recovery F.72, incluida la intersección de cada operación de `memblock` con el bloque. La verificación pública recalcula la geometría, las páginas gestionadas y los 720 órdenes. Solo conserva el recuento agregado de operaciones.

## Linux con páginas de 64 KiB sobre SLOT

**GRAIN, 26 de diciembre de 2026.** Este perfil prepara un kernel de diagnóstico para medir la memoria que Linux gestiona sin admitir franjas nuevas. El kernel no ofrece almacenamiento, red ni módulos. El firmware lee la microSD antes de iniciar Linux. El perfil de arranque normal y AUDIT mantienen su configuración.

Para las pruebas locales se usaron GCC cruzado 14.2 de Debian, las cabeceras de EDK2 y una copia limpia del [código Linux 6.12.117](https://cdn.kernel.org/pub/linux/kernel/v6.x/linux-6.12.117.tar.xz). Comparar el archivo con la [lista de sumas del proyecto Linux](https://cdn.kernel.org/pub/linux/kernel/v6.x/sha256sums.asc). Definir `SRC` como la raíz de las fuentes extraídas, `TOOLS` como carpeta de trabajo en un sistema de archivos Linux y `EDK2_SOURCE` como la ruta a EDK2 con BaseTools ya compilado. Para la simulación, usar los dos ejecutables `vm` y `vm512` de [AUDIT](#el-firmware-nativo-de-audit-en-qemu) y [PLACE](#comparación-de-place-con-288-y-512-identificadores) y la cabecera `header` de QEMU 10.0.13.

```bash
export EDK2_HEADERS="$EDK2_SOURCE"
grain=$(mktemp -d "$TOOLS/grain.XXXXXXXX")
mkdir "$grain/build" "$grain/card"
bash scripts/test_linux_grain.sh
python3 -B -m unittest discover -s scripts -p 'test_linux_grain.py'
python3 -B scripts/run_ram_grain.py --verify
bash scripts/build_linux_grain.sh "$SRC" "$grain/build"
image="$grain/build/arch/arm64/boot/Image"
bash scripts/prepare_linux_grain.sh "$image" "$grain/card"
(
  export EDK2_SOURCE
  export NATIVE_{SD_BOOT,SD_POWER,SD_FAST_READ,EXTRA_MEMORY,OS_RAM,SD_ACPI_BOOT}_LAB=1
  export NATIVE_{LINUX_RAM,LINUX_TAIL,LINUX_HIGH,LINUX_RANK,LINUX_EDGE,LINUX_SLOT,LINUX_GRAIN}_LAB=1
  bash scripts/build_native_firmware.sh
)
fd=.build/native/sd-linux-grain-lab/OPPONATIVE.fd
python3 -B scripts/run_ram_grain.py "$vm" "$vm512" "$fd" "$grain/card" "$header" > "$grain/qemu.json"
```

El [constructor](../scripts/build_linux_grain.sh) parte de `tinyconfig`. La configuración de referencia tiene SHA-256 `dd0dceb05a2c7e944ff2b4fe38ff660a8afdb907d886f602bdac3c3b5935fca9`. Dos compilaciones desde directorios vacíos produjeron el mismo `Image`. La [preparación de la tarjeta simulada](../scripts/prepare_linux_grain.sh) utiliza ese binario exacto. Deja el ejecutable de trabajo `init` fuera de `EFI/OPPO/GRAIN/`. El simulador usa solo `LINUX.EFI` e `INITRD.GZ`. Ninguno de estos pasos accede a un teléfono.

El [ejecutor](../scripts/run_ram_grain.py) fija las huellas del FD y ambos archivos. Comprueba cinco arranques de Linux y un fallo de lectura. `--verify` revisa el [registro guardado](../evidence/ram-grain-2026-12-26.json) y las huellas locales del modelo. Para repetir la captura de descriptores y la traza se necesitan los dos ejecutables. Los recuentos de accesos pueden variar. Las parejas con y sin observador deben conservar el mismo resultado. `python3 -B scripts/linux_ram_grain.py` lee las doce filas de la pantalla por la entrada estándar y comprueba las cuentas sin iniciar QEMU.

## Cuatro GiB en un proceso de Linux

El [informe de la carga](HARDWARE_VALIDATION.md#cuatro-gib-en-un-proceso-de-linux) se comprueba sin QEMU, con la geometría pública y los contadores guardados. Los registros de cada acceso se vuelven a generar al repetir los arranques.

```bash
python3 -B scripts/run_ram_four_gib.py --verify
python3 -B -m unittest discover -s scripts -p 'test_ram_four_gib.py'
```

Después de las [franjas con una página excluida](#franjas-con-una-página-excluida), conservar el FD de `guard-all`, la ruta `IMAGE` y la cabecera del complemento de QEMU 10.0.13. Se necesita memoria suficiente para un invitado de 6 GiB. Las cuatro ejecuciones son secuenciales. Se compila un segundo FD con un selector exclusivo de la máquina virtual. No se preparan archivos para el teléfono.

```bash
bash scripts/test_virt_low_windows.sh
python3 -B scripts/build_ram_virt.py slot --plan-limit
out=.build/ram-virt/guard-limit
python3 -B scripts/run_ram_four_gib.py "$IMAGE" .build/ram-virt/qemu-plugin.h > "$out/four.json"
```

El [ejecutor](../scripts/run_ram_four_gib.py) genera un único initrd. El primer arranque debe devolver `END 1` antes de `mmap`. El segundo usa el plan de 29 franjas sin complementos y comprueba el orden de las páginas con `pagemap`. En los otros dos se cargan juntos el observador de firmware y el de la asignación anónima. La verificación local admite recompilaciones con otra huella del FD y exige que los tres arranques del plan ampliado utilicen exactamente los mismos archivos. Las páginas concretas que elige Linux pueden variar. El [registro de referencia](../evidence/ram-four-gib-2026-12-26.json) incluye las huellas de las tres fuentes originales del observador de firmware y de las tres copias adaptadas para la carga.

El ejecutor exige los cuatro informes completos. Si el invitado sale sin informe, la ejecución falla. Conservar ese fallo en el registro aunque una repetición posterior termine bien.

## Coste de SWIOTLB en Linux directo

El [ejecutor de 30 arranques](../scripts/run_ram_swiotlb.py) utiliza las dependencias del [ensayo de presupuesto](#presupuesto-de-ram-con-linux-directo). El kernel y el archivo de inicio se cotejan con las huellas de referencia. No se prepara ningún medio para la placa.

```bash
mkdir -p .build/ram-virt
python3 -B scripts/run_ram_swiotlb.py "$IMAGE" --jobs 2 > .build/ram-virt/swiotlb.json
python3 -B -m unittest discover -s scripts -p 'test_ram_swiotlb.py'
cmp .build/ram-virt/swiotlb.json evidence/ram-swiotlb-2026-12-25.json
```

Para cada geometría se compara el control automático con nueve cantidades explícitas. El verificador exige la línea de arranque exacta, las ocho áreas, el redondeo previsto, el intervalo bajo completo y la concordancia entre `memblock`, los estados de página y los contadores. Exige también que los casos de control de SLOT y del conjunto amplio reproduzcan la serie anterior. [Resultados y límites](HARDWARE_VALIDATION.md#coste-de-swiotlb-en-linux-directo)

## Saturación y fragmentación de SWIOTLB en QEMU

Se necesitan el kernel de SLOT, las herramientas del [presupuesto de RAM](#presupuesto-de-ram-con-linux-directo), `make`, `pahole` y las cabeceras `HEADERS` de la [prueba de migración](#migración-de-memoria-bajo-carga-en-qemu). El [ejecutor](../scripts/run_ram_dma.py) compila un módulo ARM64 y un inicio de laboratorio para el Linux virtual desechable. El módulo no se instala en el equipo anfitrión ni se incorpora al medio de EDK2.

```bash
mkdir -p .build/ram-virt
python3 -B scripts/run_ram_dma.py "$IMAGE" "$HEADERS" > .build/ram-virt/dma.json
python3 -B -m unittest discover -s scripts -p 'test_ram_dma.py'
cmp .build/ram-virt/dma.json evidence/ram-dma-2026-12-25.json
```

El control automático y ocho tamaños explícitos se cruzan con tres árboles. El programa exige los avisos esperados del kernel por el módulo externo sin firma, los contadores de `debugfs`, la conservación de los datos y el reinicio de cada invitado. El informe compara la memoria previa a la carga con los [30 controles de presupuesto](#coste-de-swiotlb-en-linux-directo). El tamaño y las huellas del archivo de inicio dependen del compilador y de las cabeceras. [Resultados y límites](HARDWARE_VALIDATION.md#saturación-y-fragmentación-de-swiotlb-en-qemu)

## Migración de memoria bajo carga en QEMU

El ensayo usa el kernel de SLOT y el [arranque directo](#presupuesto-de-ram-con-linux-directo). Se necesitan también el encabezado de complementos de QEMU 10.0.13, GLib, `pkg-config`, `make`, `pahole` y un árbol de cabeceras de `6.12.117+deb13-arm64` preparado para compilar módulos desde el host. `HEADERS` señala el directorio que contiene el `Makefile` de Kbuild y `Module.symvers`. La ejecución de referencia empleó el compilador cruzado de GNU y `pahole` 1.30.

```bash
python3 -B scripts/run_ram_migration.py "$IMAGE" "$HEADERS" .build/ram-virt/qemu-plugin.h \
  > .build/ram-virt/migration.json
python3 -B -m unittest discover -s scripts -p 'test_ram_migration.py'
```

El [ejecutor](../scripts/run_ram_migration.py) construye tres módulos para el invitado y un archivo de inicio privado. Los módulos de laboratorio se cargan solo en el Linux simulado. Cada arranque requiere el árbol de `virt`, el kernel previsto y dos áreas de CMA. El proceso [virt-migrate](../scripts/qemu-hardware/virt-migrate.c) conserva 3,5 GiB de datos anónimos durante dos solicitudes del controlador. Un [observador de CPU](../scripts/qemu-hardware/ram-migrate-watch.c) compara las direcciones, los valores y el orden de ocho pasadas con el mapa de páginas del proceso. Otro [observador](../scripts/qemu-hardware/cma-consumer/lab_pool_pages.c) cuenta las páginas libres en el asignador general y en las listas de la CPU, las mapeadas y las que conservan referencias.

El [verificador](../scripts/ram_migration_checks.py) exige que se muevan exactamente las páginas que ocupaban los intervalos prestados. Comprueba la entrega, la liberación en orden inverso, la cancelación, el rechazo sin asociación y el reinicio del invitado. La ubicación inicial de las páginas y el reparto entre listas pueden variar. Se comparan las relaciones entre los contadores de la misma ejecución. [Resultados y límites](HARDWARE_VALIDATION.md#migración-de-memoria-bajo-carga-en-qemu)

## Ensayo de 30 tramos con aislamiento

Se necesitan el árbol EDK2 indicado para RANK, el mismo `KERNEL` con stub EFI, GCC AArch64, Clang, las herramientas de AAVMF y QEMU, `pyelftools` y `dump.erofs` con soporte de `--cat`. En PC, `BACKUPS` contiene las imágenes originales, `CAPTURE` corresponde al recovery con traza completa y `VENDOR` es el archivo `vendor.img` de F.72. El [informe de referencia](../evidence/connectivity-modules-2026-12-15.json) contiene sólo metadatos agregados.

```sh
export EDK2_SOURCE="$PWD/third_party/edk2" EDK2_HEADERS="$PWD/third_party/edk2"
python3 -B scripts/inspect_connectivity_modules.py "$BACKUPS" "$CAPTURE" "$VENDOR"
bash scripts/test_lk_inventory.sh "$CAPTURE/runtime.dtb"
bash scripts/test_ram_isolation.sh
bash scripts/test_ram_exclusions.sh
bash scripts/test_bds.sh
bash scripts/test_sd_read.sh
NATIVE_SD_BOOT_LAB=1 NATIVE_SD_POWER_LAB=1 NATIVE_SD_FAST_READ_LAB=1 \
  NATIVE_EXTRA_MEMORY_LAB=1 NATIVE_OS_RAM_LAB=1 NATIVE_SD_ACPI_BOOT_LAB=1 \
  NATIVE_LINUX_RAM_LAB=1 NATIVE_LINUX_TAIL_LAB=1 NATIVE_LINUX_HIGH_LAB=1 \
  NATIVE_LINUX_RANK_LAB=1 NATIVE_LINUX_PREFIX_LAB=1 bash scripts/build_native_firmware.sh
out=.build/native/sd-linux-prefix-lab
sec="$EDK2_SOURCE/.build/OppoNative/RELEASE_GCC/AARCH64/OppoReno5LitePkg/Sec/OppoSec/DEBUG/OppoSec.dll"
aarch64-linux-gnu-objdump -d "$sec" > "$out/sec.dis"
python3 -B scripts/check_sec_stack.py "$out/sec.dis"
for relocate in 0 1; do
  QEMU_PREFIX_SWEEP=1 QEMU_RANK_SWEEP=1 QEMU_RAM_GAP_RELOCATE=$relocate bash scripts/test_qemu_hardware.sh
done
media=$(NATIVE_LINUX_TAIL_LAB=1 NATIVE_LINUX_RAM_ACCOUNTING=1 NATIVE_LINUX_HIGH_LAB=1 \
  NATIVE_LINUX_RANK_LAB=1 NATIVE_LINUX_PREFIX_LAB=1 bash scripts/prepare_linux_ram_media.sh "$KERNEL")
for mem in 6400 7168; do
  for cpu in 2 8; do
    python3 -B scripts/test_linux_ram_screen.py "$media" --tails --compare-guarded \
      --reserve-ssmr-mib 400 --fence-candidates --memory-mib "$mem" --smp "$cpu"
  done
done
python3 -B -m unittest discover -s scripts -p 'test_*.py'
```

`NATIVE_LINUX_PREFIX_LAB` hereda las comprobaciones de RANK, incluida la franja alta. El inspector exige que la identidad específica de SEC, BDS, el manifiesto y las opciones de Linux correspondan sólo a PREFIX. Los dos archivos de este ensayo son `EFI/OPPO/PREFIX/LINUX.EFI` e `INITRD.GZ`. Sus huellas deben coincidir con el [grupo de máquinas virtuales](../evidence/linux-prefix-qemu-2026-12-15.json). Los perfiles anteriores siguen disponibles por separado.

El lector `python3 -B scripts/linux_ram_accounting.py --prefix < pantalla.txt` requiere doce filas, identidad `LINUX PREFIX KIB`, los 182 400 KiB completos en `P`, las separaciones sin descriptores (`G 0`), las reservas del control de segundo banco, ganancia neta positiva y residuo cero. Conservar por separado cualquier observación de rechazo en SEC o BDS. En ese caso falta una medición de Linux.

## Ensayo de los primeros 256 MiB del segundo banco

El perfil `NATIVE_LINUX_RANK_LAB` amplía el de 96 MiB y usa una ruta privada distinta. Compilar en PC con el árbol revisado de EDK2, un `Image` ARM64 con stub EFI y la captura de recovery. La lectura de imágenes originales se explica en la sección siguiente.

```sh
export EDK2_SOURCE="$PWD/third_party/edk2" EDK2_HEADERS="$PWD/third_party/edk2"
NATIVE_SD_BOOT_LAB=1 NATIVE_SD_POWER_LAB=1 NATIVE_SD_FAST_READ_LAB=1 \
  NATIVE_EXTRA_MEMORY_LAB=1 NATIVE_OS_RAM_LAB=1 NATIVE_SD_ACPI_BOOT_LAB=1 \
  NATIVE_LINUX_RAM_LAB=1 NATIVE_LINUX_TAIL_LAB=1 NATIVE_LINUX_HIGH_LAB=1 \
  NATIVE_LINUX_RANK_LAB=1 bash scripts/build_native_firmware.sh
sec=third_party/edk2/.build/OppoNative/RELEASE_GCC/AARCH64/OppoReno5LitePkg/Sec/OppoSec/DEBUG/OppoSec.dll
out=.build/native/sd-linux-rank-lab
aarch64-linux-gnu-objdump -d "$sec" > "$out/sec.dis"
python3 -B scripts/check_sec_stack.py "$out/sec.dis"
bash scripts/test_lk_inventory.sh "$CAPTURE/runtime.dtb"
bash scripts/test_bds.sh
bash scripts/test_sd_read.sh
for relocate in 0 1; do
  QEMU_RANK_SWEEP=1 QEMU_RAM_GAP_RELOCATE=$relocate bash scripts/test_qemu_hardware.sh
done
rank=$(NATIVE_LINUX_TAIL_LAB=1 NATIVE_LINUX_RAM_ACCOUNTING=1 \
  NATIVE_LINUX_HIGH_LAB=1 NATIVE_LINUX_RANK_LAB=1 \
  bash scripts/prepare_linux_ram_media.sh "$IMAGE")
for cpus in 2 8; do
  for mib in 6400 7168; do
    python3 -B scripts/test_linux_ram_screen.py "$rank" --tails --smp "$cpus" \
      --memory-mib "$mib" --reserve-ssmr-mib 400 --fence-candidates --compare-rank
  done
done
python3 -B -m unittest discover -s scripts -p 'test_*.py'
```

El inspector debe reconocer el par de identificadores `RANK` de SEC y BDS, el plazo de 1 800 s y la opción de Linux correspondiente. El manifiesto distingue el ensayo de doble reserva del anterior. Revisar `PASS rank pin`, `PASS rank faults` y `PASS high release`. En QEMU, `RESERVE.EFI` sólo prepara las tres variantes virtuales. En el perfil `RANK` se fijan los modos de los cuatro elementos de `newc` y se eliminan los datos de fecha, usuario e inodo del equipo que compila. Para el teléfono se comprueban las huellas de `EFI/OPPO/RANK/LINUX.EFI` e `INITRD.GZ` frente al [registro de simulación](../evidence/linux-rank-qemu-2026-12-15.json).

La orden `python3 -B scripts/linux_ram_accounting.py --rank < pantalla.txt` comprueba las doce líneas transcritas. Exige 262 144 KiB completos en `RANK` y distingue páginas con otro tipo de descriptor (`X`), cantidad de descriptores (`N`) y páginas sin descripción. `TYPE 255` indica varias clases o atributos y `ATTR` reúne los bits observados. La orden devuelve error si la cuenta deja un residuo. Conservar la captura original en privado aunque falle.

## Comparación del segundo banco con las imágenes de fábrica

Usar el directorio privado con `boot.bin`, `recovery.bin`, `lk.bin` y `lk2.bin` del equipo. La captura debe contener `capture.json`, `runtime.dtb`, `iomem.txt`, `meminfo.txt` y `ram-trace.txt` de una misma sesión completa. El [comparador](../scripts/inspect_second_rank.py) sólo lee archivos en la PC. La salida de referencia conserva las medidas agregadas.

```sh
python3 -B scripts/inspect_second_rank.py "$BACKUPS" "$CAPTURE"
python3 -B -m unittest discover -s scripts -p test_second_rank.py
```

## Ensayo de 96 MiB con reserva temporal

El modo `NATIVE_LINUX_HIGH_LAB` depende del control de 31 franjas. Mantiene ese modo disponible por separado. Los comandos siguientes preparan y prueban el candidato en PC. `EDK2_SOURCE` y `EDK2_HEADERS` deben apuntar a las fuentes de EDK2 revisadas. Las pruebas con Linux usan un `Image` ARM64 con stub EFI.

```sh
export EDK2_SOURCE="$PWD/third_party/edk2" EDK2_HEADERS="$PWD/third_party/edk2"
NATIVE_SD_BOOT_LAB=1 NATIVE_SD_POWER_LAB=1 NATIVE_SD_FAST_READ_LAB=1 \
  NATIVE_EXTRA_MEMORY_LAB=1 NATIVE_OS_RAM_LAB=1 NATIVE_SD_ACPI_BOOT_LAB=1 \
  NATIVE_LINUX_RAM_LAB=1 NATIVE_LINUX_TAIL_LAB=1 NATIVE_LINUX_HIGH_LAB=1 \
  bash scripts/build_native_firmware.sh
bash scripts/test_lk_inventory.sh "${DTB:?Use a private recovery FDT}"
bash scripts/test_bds.sh
bash scripts/test_sd_read.sh
bash scripts/test_qemu_hardware.sh
QEMU_RAM_GAP_RELOCATE=1 bash scripts/test_qemu_hardware.sh
high=$(NATIVE_LINUX_TAIL_LAB=1 NATIVE_LINUX_RAM_ACCOUNTING=1 NATIVE_LINUX_HIGH_LAB=1 \
  bash scripts/prepare_linux_ram_media.sh /ruta/al/Image)
for cpus in 2 8; do
  for mib in 6400 7168; do
    python3 -B scripts/test_linux_ram_screen.py "$high" --tails --high-media --smp "$cpus" \
      --memory-mib "$mib" --reserve-ssmr-mib 400 --fence-candidates --compare-high-gap
  done
done
python3 -B -m unittest discover -s scripts -p 'test_*.py'
```

Revisar `.build/native/sd-linux-high-lab/OPPONATIVE.fd` con el inspector de laboratorio. Para la pila, aplicar `scripts/check_sec_stack.py` al desensamblado del SEC de esa misma compilación. El medio incluye sólo `EFI/OPPO/HIGH/LINUX.EFI` e `INITRD.GZ`. El programa `RESERVE.EFI` pertenece a la máquina virtual. La versión V2 del [perfil alto](HARDWARE_VALIDATION.md#reserva-alta-durante-la-carga-de-linux) mantiene la franja asignada durante `LoadImage`. El ensayo de QEMU debe mostrar `PASS high pin` y `PASS high release`. Linux conserva `maxcpus=1` en las cuatro configuraciones.

#### Medición de la franja alta en el teléfono

El modo `--high` del validador exige las doce líneas, `GAP 98304` y `HELD 0`. El modo `--observe-high` exige que las variaciones de EFI baja, EFI alta y memoria presente frente al control sean 0, 98 304 y 98 304 KiB respectivamente. Conserva las comprobaciones de las reservas y permite estudiar una cobertura local parcial sin certificar la franja completa. Los dos modos fallan si queda un residuo en la suma de Linux. La salida virtual con una banda SSPM de 524 288 KiB se procesa por separado.

```sh
python3 -B scripts/linux_ram_accounting.py --observe-high < evidence/linux-high-accounting-cph2205-2026-12-15.txt
```

Para la [medición de V2](HARDWARE_VALIDATION.md#linux-con-los-96-mib-altos-en-el-cph2205) se esperan `delta_previous_tails_kib=96064`, `high_unclassified_kib=8` y `residual_kib=0`. Con `--high` se espera rechazo, ya que `GAP` indica 98 296 KiB.

## Intervalo alto anterior a SSMR

Para el [análisis de la reserva](HARDWARE_VALIDATION.md#los-96-mib-anteriores-a-ssmr), usar el FDT de recovery, el árbol de recursos y el registro de SSMR de la captura privada. `CONFIG` designa la configuración extraída del kernel original. `OPPO_TREE` apunta a una copia sin compilar del [kernel de referencia de OPPO](https://github.com/oppo-source/android_kernel_oppo_mt6779/tree/235dfa346382bc864a73f37d2753cd491a072570). La prueba requiere Clang con destino AArch64, llvm-nm y bc. Prepara las cabeceras de límites, tiempo y configuración en un directorio temporal. Sólo compila un objeto para medir los tamaños y desplazamientos definidos en las cabeceras. El informe `vmemmap_geometry` compara la colocación calculada con la reserva registrada y mantiene en cero la memoria incorporada.

```sh
python3 -B scripts/check_arm64_page_layout.py "$OPPO_TREE" "$CONFIG"
python3 -B scripts/inspect_lk_memory.py "$DTB" "$IOMEM" --ssmr-log "$SSMR_LOG" \
  --vmemmap-config "$CONFIG" --reference-tree "$OPPO_TREE"
```

Para la simulación independiente, generar de nuevo el medio `$accounting` del apartado anterior con los contadores `GAP` y `HELD`. El comparador exige aumentos de 0, 49 152 y 98 304 KiB en EFI alta y la misma cantidad de EFI baja en cada serie. Los controles del teléfono admiten las doce líneas históricas. Si aparecen los dos campos nuevos, ambos deben valer cero en el perfil de las 31 franjas.

```sh
for mib in 6400 7168; do
  python3 -B scripts/test_linux_ram_screen.py "$accounting" --tails --memory-mib "$mib" \
    --reserve-ssmr-mib 400 --fence-candidates --compare-high-gap
done
```

## Traza virtual de memoria dispersa

Desde Linux se necesita un árbol limpio de [Linux 4.19.191](https://cdn.kernel.org/pub/linux/kernel/v4.x/linux-4.19.191.tar.xz), un directorio de salida vacío en un sistema de archivos Linux, GCC cruzado AArch64 con libc estática, QEMU de sistema y de usuario, `dtc` y `fdtoverlay`. La suma del archivo fuente se contrasta con la [lista de kernel.org](https://cdn.kernel.org/pub/linux/kernel/v4.x/sha256sums.asc). Aquí se usaron GCC 14.2.0 y QEMU 10.0.13. Las fechas de compilación y la ruta del compilador pueden cambiar el hash de `Image`.

```sh
sha256sum linux-4.19.191.tar.xz
# b526bb70f18ab3fd4bae2bb31dd278f91b13a671b5137dbfb71580b47f3ea9c9
JOBS=8 bash scripts/build_sparse_guest.sh "$SRC" "$OUT"
for mode in reference default-log silent shifted; do
  python3 -B scripts/test_sparse_guest.py "$OUT/arch/arm64/boot/Image" --mode "$mode"
done
bash scripts/test_capture_transport.sh
bash scripts/build_capture_init.sh
bash scripts/build_capture_init.sh --trace-memory
python3 -B -m unittest discover -s scripts -p 'test_*.py'
```

El [ensayo de QEMU](HARDWARE_VALIDATION.md#traza-de-la-reserva-en-linux-419191) inicia un PID 1 de prueba con el mismo filtro de `/dev/kmsg` que el perfil privado. El informe JSON de la última línea contiene los contadores de cada modo. El huésped de prueba ejecuta el recolector y se apaga. El firmware del teléfono permanece fuera de la máquina virtual.

El ensayo de transporte comprueba el filtro con ASan y UBSan en el host y repite las pruebas mediante `qemu-aarch64`. Prueba los dos emisores ARM64 contra el receptor de Python con archivos en memoria, una transferencia de 1 MiB, un archivo ausente y un plazo ya vencido. La comunicación usa la salida estándar del proceso. La enumeración física del gadget y el controlador USB no se prueban aquí.

La compilación normal usa `.build/diagnostic`. La segunda usa `.build/diagnostic-memory` y exige `OPPO-DIAG/2`. Ambos ejecutables rechazan el arranque accidental como proceso ordinario. Para analizar una [captura privada](RECOVERY_DIAGNOSTICS.md#traza-opcional-de-memoria) ya recibida, ejecutar `python3 -B scripts/inspect_sparse_trace.py "$CAPTURE"`. Los archivos completos se conservan fuera del repositorio.

## Análisis de la traza del recovery

Desde la raíz del repositorio, con `CAPTURE` apuntando fuera del árbol público al directorio verificado del segundo ensayo, se puede reproducir el [balance de la placa](HARDWARE_VALIDATION.md#reservas-del-kernel-de-recovery-en-el-cph2205) sin conectar el teléfono.

```bash
python3 -B -m unittest discover -s scripts -p 'test_sparse_trace.py'
python3 -B scripts/inspect_sparse_trace.py "$CAPTURE" | \
  diff -u evidence/linux-recovery-ram-cph2205-2026-12-15.json -
```

El analizador coteja el FDT, los contadores, los recursos y la traza de un único arranque. Rechaza secuencias truncadas, asignaciones parciales, liberaciones sin reserva y cambios en la cuenta de páginas. El primer ensayo solo es apto para `--profile-only`. Los casos sintéticos y los cuatro arranques de QEMU se pueden ejecutar sin las capturas privadas.

## Comprobación de conectividad y coprocesadores

Las pruebas sintéticas se ejecutan desde la raíz sin conectar el teléfono. Para repetir el contraste con capturas, usar el FDT compacto de recovery en `DTB`, el árbol de recursos de Linux en `IOMEM` y los registros de arranque en `SSMR_LOG` y `LK_LOG`. El argumento opcional `--scp-log` acepta un registro independiente del controlador SCP de fábrica. Mantener estos archivos en privado.

```sh
python3 -B -m unittest discover -s scripts -p 'test_*memory.py'
python3 -B scripts/inspect_connectivity_memory.py "$DTB" "$IOMEM" --ssmr-log "$SSMR_LOG"
python3 -B scripts/inspect_dsp_memory.py "$DTB" "$IOMEM" "$LK_LOG" --scp-log "$SCP_LOG"
EDK2_HEADERS=/ruta/a/edk2 bash scripts/test_lk_inventory.sh "$DTB"
EDK2_SOURCE=/ruta/a/edk2 NATIVE_LK_MEMORY_PROBE=1 bash scripts/build_native_firmware.sh
```

Los informes de Python usan bytes. En el [inventario de SEC](HARDWARE_VALIDATION.md#inventario-de-conectividad-y-coprocesadores), `LK CONSUMER PROFILE` resume la revisión del FDT y la cobertura de LK. Si coincide, las líneas siguientes detallan el estado de las solicitudes y las cantidades en KiB. Este perfil termina en SEC. No inicia Linux ni cambia el plan de memoria.

## Simulación de la zona de SSPM

Desde la raíz del proyecto, con los archivos de `TAILS` preparados en `$media` como en el apartado anterior, ejecutar las siguientes pruebas en PC. La captura privada `$DTB` es opcional. Sin ella, la prueba de LK utiliza los datos sintéticos.

```sh
export EDK2_HEADERS=/ruta/a/edk2
bash scripts/test_lk_inventory.sh ${DTB:+"$DTB"}
bash scripts/test_ram_exclusions.sh
bash scripts/test_bds.sh
bash scripts/test_sd_read.sh
bash scripts/build_framebuffer_lib.sh
for layout in 0 1; do
  QEMU_RAM_GAP_RELOCATE=$layout bash scripts/test_qemu_hardware.sh
done
for mib in 6400 7168; do
  python3 scripts/test_linux_ram_screen.py "$media" --tails --memory-mib "$mib" \
    --reserve-ssmr-mib 400 --fence-candidates --compare-split-band
done
```

La prueba de LK activa `OPPO_HOST_SSPM_PROJECTION` sólo en los binarios de ensayo. El laboratorio de AAVMF compila `OPPO_QEMU_SSPM_SWEEP` únicamente en la aplicación de QEMU. La comparación de Linux arranca tres máquinas virtuales en paralelo, cada una con una copia temporal de los mismos archivos. El resultado incluye los SHA-256 y las diferencias frente al control. Se exige el cambio exacto de RAM baja, se admite como máximo una página de variación en RAM alta y se comprueban el reinicio y los contadores de reserva. [Valores medidos](HARDWARE_VALIDATION.md#simulación-de-28-y-63-intervalos-en-ram-baja)

Para comprobar la pila inicial, conservar la salida de GNU objdump después de compilar **cada perfil** y antes de construir el siguiente. Usar el `OppoSec.dll` con símbolos del mismo árbol de EDK2 que produjo el FD. Ejemplo para el perfil de Linux con las 31 franjas.

```sh
edk2=/ruta/a/edk2
sec="$edk2/.build/OppoNative/RELEASE_GCC/AARCH64/OppoReno5LitePkg/Sec/OppoSec/DEBUG/OppoSec.dll"
dis=.build/native/sd-linux-tail-lab/sec.dis
aarch64-linux-gnu-objdump -d "$sec" > "$dis"
python3 scripts/check_sec_stack.py "$dis"
```

El verificador sigue los saltos, las llamadas directas y los visitantes conocidos hasta el cambio de pila. Rechaza destinos desconocidos, alturas inconsistentes y resultados superiores a 16 KiB. Si otra versión del compilador produce una secuencia no admitida, revisar el ensamblado antes de aceptar la cifra.

## Medición de MemTotal en Linux desde microSD

Este perfil carga un kernel ARM64 con EFI stub y un initramfs con un programa de medición. Ambos residen en `EFI/OPPO/RAMLAB` en la microSD. La ruta de WinPE sigue disponible para su propio perfil de arranque. El firmware conserva el mapa de LK y el perfil MSDC1 de cuatro bits a 13 MHz. Para aislar la medición de la RAM, Linux arranca con un solo núcleo.

```sh
EDK2_SOURCE=/ruta/a/edk2 NATIVE_SD_BOOT_LAB=1 NATIVE_SD_POWER_LAB=1 \
  NATIVE_SD_FAST_READ_LAB=1 NATIVE_EXTRA_MEMORY_LAB=1 NATIVE_OS_RAM_LAB=1 \
  NATIVE_SD_ACPI_BOOT_LAB=1 NATIVE_LINUX_RAM_LAB=1 bash scripts/build_native_firmware.sh
media=$(EDK2_HEADERS=/ruta/a/edk2 bash scripts/prepare_linux_ram_media.sh /ruta/al/Image)
python3 scripts/test_linux_ram_screen.py "$media" --memory-mib 4096
python3 scripts/test_linux_ram_screen.py "$media" --memory-mib 6144
for mib in 0 200 400; do
  python3 scripts/test_linux_ram_screen.py "$media" --memory-mib 7168 --reserve-ssmr-mib "$mib"
done
python3 scripts/test_linux_ram_screen.py "$media" --memory-mib 7168 --reserve-ssmr-mib 400 --fence-candidates
python3 scripts/test_linux_ram_screen.py "$media" --memory-mib 1536 --reserve-ssmr-mib 0
python3 scripts/test_linux_ram_screen.py "$media" --memory-mib 1803 --reserve-ssmr-mib 0
python3 scripts/test_linux_ram_screen.py "$media" --memory-mib 1803 --reserve-ssmr-mib 0 --reserve-first-tail
```

El FD se genera en `.build/native/sd-linux-ram-lab/OPPONATIVE.fd`. La preparación de los archivos requiere GCC cruzado para AArch64 con libc estática, cpio, gzip y Python 3. El kernel necesita soporte integrado para EFI, ACPI, el framebuffer EFI, devtmpfs e initramfs comprimido con gzip. El script deja `LINUX.EFI` e `INITRD.GZ` en el árbol de salida del PC.

La prueba arranca esos archivos desde FAT con AAVMF, QEMU AArch64 y las opciones del perfil del teléfono. Con `efi=debug`, Linux registra los descriptores del mapa que recibió al arrancar. El programa comprueba la versión, el tamaño y la cantidad de descriptores, aplica el mismo recuento de RAM de propósito general que `RamHandoff` y lee `MemTotal` y `CmaTotal` de `/proc/meminfo`. Comprueba las tablas ACPI y presenta ambas mediciones en la pantalla `LINUX EFI RAM MEASURED`. Un mapa incompleto produce `FAIL EFI MAP`. QEMU verifica la pantalla y el reinicio solicitado por el invitado tras 60 segundos.

El contador `SSMR RESERVED KIB` suma las páginas que Linux recibió con tipo `EfiReservedMemoryType` dentro de `[0x1a6000000, 0x1bf000000)`. Para reproducirlo en QEMU, la opción `--reserve-ssmr-mib` requiere clang y lld-link cuando el tamaño es positivo. El script compila una aplicación EFI auxiliar en el disco temporal del invitado. Esta pide las páginas por dirección antes de cargar Linux. El valor cero sirve como control. El perfil del OPPO construye su descriptor en SEC después de validar la cobertura en la tabla de LK del arranque.

Con 1536 MiB, la RAM de la máquina `virt` termina justo antes de los candidatos. Con 1803 MiB termina a mitad de la franja 17. En este segundo caso, `--reserve-first-tail` permite repetir el arranque tras marcar como `EfiReservedMemoryType` los 10 MiB completos de la primera franja. También requiere clang y lld-link. El script comprueba cuántos KiB quedan sin descriptor según el extremo de la RAM virtual.

## Laboratorio de instalación ACPI

```console
EDK2_HEADERS=/ruta/a/edk2 bash scripts/test_acpi_install.sh
EDK2_HEADERS=/ruta/a/edk2 bash scripts/test_acpi_binding.sh
EDK2_HEADERS=/ruta/a/edk2 bash scripts/test_acpi_probe.sh
EDK2_SOURCE=/ruta/a/edk2 NATIVE_ACPI_PROFILE_LAB=1 NATIVE_ACPI_INSTALL_LAB=1 bash scripts/build_native_firmware.sh
```

La salida de esta variante es `.build/native/acpi-install-lab/OPPONATIVE.fd`.
El script compila en PC y no realiza operaciones sobre el teléfono. El inspector
y `prepare_native_lab.py` comprueban que el FD y el manifiesto indiquen instalación
ACPI aislada, con plazo de 90 segundos y sin controlador SD. Las opciones
normales y de solo observación no activan el instalador. Véase [ACPI.md](ACPI.md).

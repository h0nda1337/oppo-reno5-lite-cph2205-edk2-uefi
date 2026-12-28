# Windows 11 Pro ARM64 desde microSD · intento 46

El [45](MICROSD.md#winpe-arm64-con-mezcla-constante-45) llegó a la consola de
WinPE y al panel que midió 4 220 592 KiB de memoria física. El 46 cambia
la ruta de arranque para medir hasta dónde llega Windows de escritorio
con el mismo mapa GRAIN, la misma mezcla opaca y el lector MSDC1 a 48 MHz.

## Dos sistemas de archivos y un límite

La tarjeta conserva su FAT32. En `EFI/OPPO/W11LAB46` hay 13 archivos de
datos y un índice. EDK2 los presenta como un disco GPT independiente de
66 GiB lógicos. En el PC se aplicó la edición **Professional, Client,
ARM64, es-MX, 24H2, 26100.4349** a la partición NTFS de esa imagen.
BCDBoot preparó la partición de sistema EFI en una máquina virtual aislada.

| Partición de la imagen | Primer sector | Último sector | Función |
| --- | ---: | ---: | --- |
| ESP | 2 048 | 526 335 | FAT32 de 256 MiB con el gestor y el BCD |
| MSR | 526 336 | 559 103 | Reserva de 16 MiB |
| Windows | 559 104 | 138 409 983 | NTFS con el sistema de escritorio |

El cargador procede de `\EFI\Microsoft\Boot\bootmgfw.efi` en la ESP
virtual. Su BCD apunta a `\Windows\System32\winload.efi` y al volumen NTFS
para `device` y `osdevice`. La comprobación offline del registro dio
`InstallationType=Client` y ausencia de `MiniNT`. Se verificaron en el PC
las firmas de Microsoft de `bootmgfw.efi`, `winload.efi`, `ntoskrnl.exe`
y `explorer.exe`. El `boot.wim` del 42 se conserva en la tarjeta y queda
fuera de esta ruta.

**El límite está en la entrega del disco.** WinPE podía continuar desde el
disco RAM `X:`. El Windows aplicado necesita seguir leyendo su volumen
de sistema. Al salir de los servicios de arranque, el lector de EDK2 cierra
el disco virtual. Para continuar, Windows necesitaría reconocer el medio y
reconstruir la misma vista de los sectores. Reconocer solo el FAT32 exterior
sería insuficiente. Una sesión persistente también necesitaría un destino de
escritura probado.

## Lecturas y comprobaciones

- [El empaquetador](../scripts/pack_windows_sd.py) comprueba el MBR
  protector, las dos GPT y los sectores de arranque. Conserva los primeros
  16 MiB y omite páginas enteras de ceros en el resto de la imagen. Cada una
  de las 1 081 344 entradas indica el ordinal de una página de 64 KiB y su
  CRC32. Un ordinal cero representa una página de ceros.
- Se guardaron **203 841 páginas** en `PART00.BIN` a `PART12.BIN`, con un
  máximo de 1 GiB por archivo. `INDEX.BIN` ocupa 8 650 816 bytes. El conjunto
  pesa **13 367 574 592 bytes** (12,45 GiB). Los 66 GiB son el tamaño lógico
  del disco y las páginas se leen bajo demanda.
- [El control de lectura](../OppoReno5LitePkg/Drivers/OppoBdsDxe/SdWinPe.h)
  compara la huella FNV de los primeros 16 MiB a 24 MHz por PIO y a 48 MHz
  por DMA. La cifra `W46 GPT KIBPS` corresponde solo a esta segunda lectura.
  Las sumas SHA-256 por archivo se comprueban aparte.
- [El lector](../OppoReno5LitePkg/Drivers/OppoBdsDxe/WindowsDisk.c)
  resuelve las cadenas FAT antes de publicar el disco. Comprueba los tamaños,
  los ordinales, los límites y el CRC de cada página cargada. La caché de
  128 páginas ocupa 8 MiB. Un error de lectura o de integridad interrumpe
  las lecturas siguientes.
- [La integración con EDK2](../OppoReno5LitePkg/Drivers/OppoBdsDxe/SdWindows.h)
  identifica la ESP hija de ese disco, rechaza escrituras y cierra el
  dispositivo en `ExitBootServices()`. El perfil carece de controlador
  Windows para esta vista del disco. Un fallo previo al traspaso muestra
  `W46 BOOT STOPPED` y pide reiniciar en 60 segundos. Tras lanzar Windows
  se pierde la cuenta automática de WinPE.

## Qué se observó en la simulación

En el modelo del CPH2205, el primer BCD dejó la animación inmóvil al
intentar iniciar procesadores secundarios. Una muestra del núcleo invitado,
interpretada con los símbolos públicos de esa compilación, pasó por
`KeStartAllProcessors`, `HalStartNextProcessor` y
`HalpInterruptWaitForProcessorStartUp`. Esta observación se limita al modelo.

Se preparó otra copia privada del BCD con
[`onecpu`](https://learn.microsoft.com/en-us/windows-hardware/drivers/devtest/bcdedit--set)
para usar únicamente el procesador de arranque. Solo cambió esa opción
en los objetos del BCD. La modificación afectó a seis páginas de la ESP.
No se cambió el código de Windows ni la topología ACPI del teléfono.

| Ejecución en QEMU | Resultado |
| --- | --- |
| Medio sintético correcto | El programa EFI leyó dos regiones NTFS de prueba, rechazó una escritura y solicitó el reinicio tras salir de los servicios de arranque |
| 8 fallos de bus, reloj o DMA y 5 de contenido | Los 13 se detuvieron antes de intentar ejecutar el gestor |
| Imagen de Windows, CPU Cortex-A55 con `onecpu` | Pantalla azul `INACCESSIBLE BOOT DEVICE` |
| Misma imagen, CPU Cortex-A76 con `onecpu` | Misma pantalla azul |

Antes del salto apareció en ambos modelos el aviso rojo `ConvertPages`.
Su intervalo coincide con la base preferida y el tamaño de la imagen
ARM64 del gestor comprobada en la ESP. La traza mostró la reubicación
y `SD EFI LOADIMAGE RETURNED: SUCCESS`. Ese aviso precede a la animación
de Windows y es distinto de la parada del núcleo.

En las dos simulaciones con `onecpu`, el firmware mostró `W46 VIRTUAL ESP SUCCESS`,
`W46 GPT NTFS RO SUCCESS PAGES 203841`, la huella `D866FC5E01551FA3` y
4 220 592 KiB. La imagen final fue idéntica píxel por píxel. El
[código 0x7B](https://learn.microsoft.com/en-us/windows-hardware/drivers/debugger/bug-check-0x7b--inaccessible-boot-device)
indica que Windows perdió acceso a la partición del sistema durante el
arranque. Es coherente con el cierre del disco EFI. El código por sí solo
no distingue entre un problema del controlador y uno de presentación del
volumen. Los tiempos del emulador se excluyen de las mediciones de la tarjeta.

### Control con almacenamiento disponible para Windows

En una segunda placa virtual, `virt` con AAVMF y NVMe, se usaron el mismo
disco lógico y la misma ESP con `onecpu`. Todas las escrituras quedaron
en una capa QCOW2 desechable en el PC. Windows mostró **«Preparando»**.
`setupapi.dev.log` registró el inicio de `stornvme` y el registro de
instalación confirmó la fase `specialize`. En `setuperr.log` apareció
una entrada de AppHelp. Después hubo actividad de instalación. La prueba
se cerró desde el anfitrión a los 21 minutos durante la preparación,
sin observar la configuración interactiva ni el escritorio.

También cambiaron el firmware y los dispositivos anunciados al sistema,
por lo que este control sirve para comprobar la imagen y no aísla por sí
solo la causa de la parada en el modelo del OPPO.

## Comparación con el disco original en el PC

Se reprodujo una FAT32 con fragmentación y las mismas 13 partes del
ensayo. El lector C de EDK2 realizó **204 513 peticiones** contra una
referencia independiente formada por el disco original y la ESP con
`onecpu`. Las 203 841 páginas almacenadas coincidieron. Se incluyeron
lecturas que cruzan límites, huecos y posiciones seudoaleatorias.
Esta comprobación se hizo en el PC. La copia en la tarjeta se verifica
por separado mediante SHA-256.

## Resultado en el CPH2205

El teléfono llegó a la pantalla de parada de **Windows 11 ARM64**. Se leyó
`INACCESSIBLE BOOT DEVICE` y el mensaje que permitía reiniciar. Es la misma
parada observada en los dos modelos de CPU con el BCD de un procesador.
La prueba física terminó ahí, antes de la configuración inicial.

| Medida del firmware en el OPPO | Resultado |
| --- | --- |
| Memoria | `RAM GRAIN PASS`, 4 220 592 KiB en EFI, 1 486 584 bajos y 2 734 008 altos |
| Pantalla | `GOP OPAQUE SUCCESS`, lectura estable |
| Lector | 48 MHz, 4 bits, selección rápida y piloto correctos |
| Primeros 16 MiB de la imagen | 21 866 KiB/s, FNV `D866FC5E01551FA3` |
| DMA durante la comprobación | 33 inicios, 33 finales y 33 guardas correctas |
| Mapa de archivos y disco | `SUCCESS`, 203 841 páginas, ESP virtual disponible |
| Gestor de Microsoft | `LoadImage` completado tras el aviso de reubicación |

La medida de velocidad corresponde al prefijo leído por UEFI. La foto de
Windows solo permite identificar la parada. No mide el rendimiento de
Windows, su RAM disponible ni qué controlador intentó montar el volumen.

Se conservaron en la tarjeta los 14 archivos de la prueba. Se comparó el
SHA-256 de cada archivo al copiarlo. Tras el reinicio manual, Fastboot
confirmó la escritura del recovery original y se comprobó el regreso a
ColorOS F.72. Se verificaron de nuevo los 89 archivos previos por SHA-256,
los nombres y tamaños del conjunto nuevo y la huella de su índice.
La confirmación de escritura de Fastboot y el arranque de Android son
las evidencias de la restauración. No se leyó la partición de vuelta.

## Qué falta para conservar el volumen

Antes de proponer otro arranque en el teléfono, el modelo del CPH2205
debe llegar al menos a la configuración inicial de Windows 11 de escritorio
con un medio que también se pueda implementar en la placa. Un NVMe
adicional en una máquina genérica sirve como control independiente.

La [DSDT del proyecto](../OppoReno5LitePkg/Library/OppoAcpiLib/OppoAcpiLib.c)
declara los procesadores y carece de un nodo para MSDC1. La edición de
escritorio contiene `sdbus.sys`, `sdport.sys` y `sdstor.sys`. En la revisión
de `sdbus.inf` y `sdstor.inf` no se encontró una referencia explícita a
MT6779, MSDC, MediaTek o CPH2205. La ausencia de esos textos no excluye
una coincidencia genérica. Falta demostrar una asociación compatible con
el controlador de esta placa.

1. Verificar los recursos reales del lector, su identificación y el
   controlador que reconoce Windows. Microsoft documenta la
   [descripción ACPI de dispositivos](https://learn.microsoft.com/en-us/windows-hardware/drivers/bringup/device-management-namespace-objects)
   y la [pila de controladores SD](https://learn.microsoft.com/en-us/windows-hardware/drivers/sd/sd-card-driver-stack).
2. Comprobar primero una lectura de un archivo conocido desde WinPE,
   después de la salida de UEFI. Contrastar su contenido con el PC y
   mantener la tarjeta protegida contra escritura durante esa prueba.
3. Para reutilizar el formato del 46, verificar que Windows pueda reconstruir
   el mismo disco GPT a tiempo para montar el sistema. Probar la escritura
   sobre un medio desechable separado antes de plantear persistencia.
4. Registrar por separado la primera configuración, el escritorio, una
   entrada real y el segundo arranque. La aparición del logotipo o de una
   animación no acredita esta secuencia.

## Cómo repetir las pruebas en el PC

Usar Linux con almacenamiento para archivos dispersos, EDK2 y la
[plataforma de pruebas](MICROSD.md#comprobaciones-del-43-en-la-pc)
del proyecto. El archivo fuente de QEMU es el de 10.0.13 que valida el
constructor. Reservar un directorio de compilación nuevo para `--windows`.
Las pruebas siguientes generan datos sintéticos y funcionan sin el OPPO
ni archivos de Microsoft.

```bash
export EDK2_HEADERS="$EDK2_SOURCE"
python3 -B -m unittest discover -s scripts -p 'test_windows_sd.py'
bash scripts/test_windows_disk.sh
NATIVE_SD_BOOT_LAB=1 NATIVE_SD_POWER_LAB=1 NATIVE_SD_FAST_READ_LAB=1 \
NATIVE_EXTRA_MEMORY_LAB=1 NATIVE_SD_ACPI_BOOT_LAB=1 NATIVE_OS_RAM_LAB=1 \
NATIVE_WINDOWS_LAB=1 bash scripts/build_native_firmware.sh
python3 -B scripts/build_ram_machine.py "$QEMU_ARCHIVE" "$BUILD_DIR" --windows
python3 -B scripts/run_windows_lab.py "$BUILD_DIR/build/qemu-system-aarch64" \
  .build/native/sd-windows-lab/OPPONATIVE.fd --jobs 3
```

El [programa EFI de prueba](../scripts/qemu-hardware/windows-loader.c)
comprueba la selección de la ESP, el final del disco, el límite de 64 GiB
y la protección de escritura. Los datos sintéticos identifican las lecturas
de prueba sin depender de una licencia de Windows. El guion de C compila
el lector del firmware con AddressSanitizer y UndefinedBehaviorSanitizer.

Para una imagen privada ya preparada con la geometría de la tabla,
`python3 scripts/pack_windows_sd.py imagen.raw carpeta-nueva --max-mib 24320`
genera las partes y devuelve por la salida estándar un manifiesto con
tamaños y SHA-256. Guardar el manifiesto fuera de la carpeta nueva. El
presupuesto incluye el índice y excluye el espacio de gestión de FAT32.
En intentos posteriores, `python3 scripts/pack_windows_sd.py --check manifiesto.json carpeta`
compara el índice, la identificación del disco, el conjunto exacto de archivos,
sus tamaños y cada SHA-256 con el manifiesto de confianza del PC. Solo abre
los archivos en lectura y puede comprobar la copia guardada sin el disco
original de 66 GiB. El repositorio conserva el código y el
[registro resumido](../evidence/windows-11-lab-46.json).

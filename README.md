# OPPO Reno5 Lite — EDK2 UEFI

Port experimental de EDK2 para **OPPO Reno5 Lite CPH2205 / OP4F43L1**, proyecto
20295, MediaTek MT6779 (Helio P95).

**Windows 11 Pro ARM64 arrancó desde la microSD y mostró el escritorio
en el OPPO Reno5 Lite.** En la prueba 49 del 29 de diciembre de 2026
aparecieron el fondo, los iconos y la marca «Modo de prueba». La barra
de tareas y el asistente de configuración no se vieron durante la prueba.

<p align="center">
  <a href="docs/images/native-windows11-desktop-lab-49.jpg">
    <img src="docs/images/native-windows11-desktop-lab-49.jpg" width="440" alt="Escritorio de Windows 11 Pro en el OPPO. La franja inferior muestra SD OK y TÁCTIL NO DETECTADO.">
  </a>
</p>

La franja registró **1 322 MiB leídos** y 73 473 solicitudes de disco.
Los cambios de Windows ocupaban 371 MiB de los 1 024 MiB reservados en RAM.
El táctil quedó desactivado. El registro `FT3518 S03 ID 0000 OFF` sitúa
la parada en la comprobación del bus I²C, antes de leer el identificador
del panel. Al terminar, Fastboot confirmó la restauración del recovery
original y el teléfono volvió a ColorOS F.72.

En la [prueba 48 en el OPPO](docs/WINDOWS11-TOUCH.md#resultado-en-el-cph2205),
Windows se detuvo con `CRITICAL_PROCESS_DIED` tras mostrar «Un momento…».
En [dos arranques del 48 en la máquina virtual](docs/WINDOWS11-TOUCH.md#resultado-en-el-modelo-del-cph2205)
el controlador de un dedo recibió los gestos del FT3518 simulado y
desplazó la lista de países en ambos sentidos.

En el [47](docs/WINDOWS11-PORT.md#resultado-en-el-cph2205), el OPPO
seguía en «Un momento…» más de dos horas después. El
[46](docs/WINDOWS11.md#resultado-en-el-cph2205) se había detenido en
`INACCESSIBLE BOOT DEVICE`. Desde el 47, Windows usa un lector propio
para la microSD tras salir de UEFI. Los cambios de Windows se guardan en
RAM y se pierden al reiniciar.

**WinPE ARM64 arrancó desde la microSD
y mostró la consola y el panel en el OPPO**. En el
[intento 45](docs/MICROSD.md#winpe-arm64-con-mezcla-constante-45), Windows
y UEFI coincidieron en **4 220 592 KiB** de RAM física (4,025 GiB).
El [ajuste de opacidad](docs/DISPLAY_HANDOFF.md#mezcla-constante-del-plano-de-winpe-45)
hizo visible el texto con el mismo WIM del 44.

UEFI leyó los primeros 16 MiB del WIM a **21 841 KiB/s** con DMA a 48 MHz.
WinPE mostró solo `X:`, cero teclados y un procesador. En WinPE quedan
pendientes la entrada física, el acceso a la microSD y el uso de los demás
núcleos. Siguen en pausa la ampliación de RAM y la optimización del lector.
[Roadmap y criterios de aceptación](docs/ROADMAP.md)

**26 de diciembre · Recepción DMA en la microSD**

En el OPPO, [BURST con DMA](docs/MICROSD.md#burst-con-recepción-dma-a-48-mhz)
alcanzó **21,347 MiB/s sostenidos** frente a 21,369 MiB/s de ColorOS F.72.
En 4 KiB aleatorios, con PIO, la latencia mediana fue de 0,621 ms frente a
0,673 ms. Las cuatro huellas coincidieron. La prueba de lectura terminó antes
de iniciar Windows.

**26 de diciembre · Pantalla de EDK2 y lectura de la microSD**

[La entrega de pantalla](docs/DISPLAY_HANDOFF.md#comprobación-en-el-cph2205) retiró la capa amarilla heredada de LK al entrar en EDK2. Se pudieron leer las veinte pasadas de [BURST v2](docs/MICROSD.md#burst-v2-en-el-oppo-a-48-mhz). En 4 KiB aleatorios dio **6,403 MiB/s** y **0,621 ms** de mediana. En lectura sostenida alcanzó **19,484 MiB/s**, el **91,2 %** de ColorOS. Las cuatro huellas coincidieron.

**26 de diciembre · Primera comparación de las cuatro cargas de ColorOS en el OPPO**

[BURST a 48 MHz](docs/MICROSD.md#burst-en-el-oppo-a-48-mhz) superó la referencia en lecturas aleatorias de 4 KiB. Dio **6,388 MiB/s**, con mediana de **0,622 ms** y p95 de **0,731 ms**. En lectura sostenida alcanzó 19,337 de los 21,369 MiB/s de ColorOS. Las cuatro huellas coincidieron. Las mejoras se probaron en el diagnóstico de solo lectura.

**26 de diciembre · High Speed a 48 MHz en la microSD**

El [OPPO con PACE](docs/MICROSD.md#pace-en-el-oppo-a-48-mhz) leyó los primeros 16 MiB a **15,63 MiB/s**, el 82 % de la referencia de ColorOS. En 512 lecturas aleatorias de 4 KiB la mediana fue **0,789 ms** y el p95 fue **0,876 ms**. Coincidieron las seis huellas y se verificó el retorno a 13 MHz. Las cinco pasadas por carga se incorporaron en BURST.

**26 de diciembre · Lectura multibloque y cambio de reloj desde UEFI**

Con [RATE a 22,75 MHz](docs/MICROSD.md#rate-en-el-oppo-a-2275-mhz), el OPPO alcanzó **10,11 MiB/s** secuenciales y **1,238 ms** de mediana en 4 KiB aleatorios. La microSD anunció High Speed. Las dos frecuencias dieron las mismas huellas que ColorOS y se verificó el retorno a 13 MHz.

El [OPPO leyó a 6 018 KiB/s](docs/MICROSD.md#stream-en-el-oppo-a-13-mhz) con CMD18 frente a 1 315 KiB/s con CMD17, **4,58 veces más rápido** a los mismos 13 MHz. La mediana de respuesta para lecturas aleatorias de 4 KiB bajó de 3,619 a **1,521 ms**. Las huellas coincidieron con ColorOS. Es una primera pasada por perfil. La prueba sostenida de 256 MiB sigue pendiente.

**26 de diciembre · Cuánto tarda en responder la microSD en ColorOS**

La [referencia física de ColorOS F.72](docs/MICROSD.md#referencia-de-coloros-f72) queda en **19,06 MiB/s** al leer 16 MiB en peticiones de 64 KiB y **21,37 MiB/s** en lecturas sostenidas de 256 MiB con peticiones de 1 MiB. En 2 560 lecturas aleatorias de 4 KiB, la mediana fue **0,673 ms** y el 95 % terminó en **0,769 ms** o menos. El objetivo es repetir esas cargas en UEFI con la misma tarjeta, comprobar las huellas y reducir la diferencia.

**26 de diciembre · El OPPO supera los 4 GiB de RAM gestionada por Linux**

El [arranque físico de GRAIN](docs/HARDWARE_VALIDATION.md#grain-en-el-cph2205) dio **4 199 936 KiB de `MemTotal` (4 101,5 MiB)** y 4 186 240 KiB libres. El kernel reducido con páginas de 64 KiB recuperó 171,56 MiB frente a MATCH sin abrir nuevas franjas de RAM. Las doce líneas coincidieron con [dos arranques en QEMU](docs/HARDWARE_VALIDATION.md#grain-en-qemu-sobre-el-mapa-conservador). Fastboot confirmó la restauración del recovery F.72 y Android completó el arranque.

**26 de diciembre · Un proceso escribe y lee 4 GiB en QEMU**

Con 18 franjas, Linux superó los 4 GiB de memoria total pero le faltaron 30 732 KiB libres para asignar esa cantidad a un proceso. Con 29, el proceso [verificó dos patrones en 1 048 576 páginas](docs/HARDWARE_VALIDATION.md#cuatro-gib-en-un-proceso-de-linux). Quedaron **0 KiB en `MemAvailable`** bajo esa carga. Tres intentos sin observadores terminaron sin informe. La simulación permite usar direcciones que siguen excluidas en el **OPPO**, donde [BANK verificó 3,5 GiB](docs/HARDWARE_VALIDATION.md#bank-en-el-cph2205) y [MATCH midió 4 024 256 KiB](docs/HARDWARE_VALIDATION.md#match-en-el-cph2205) de memoria total.

**26 de diciembre · Dos segundos en el OPPO**

En las [257 muestras de SPM](docs/HARDWARE_VALIDATION.md#indicadores-de-spm-en-sec), el bit de estado de SSPM siguió a uno. Los campos de solicitud observados quedaron a cero y tres comprobaciones de aislamiento fallaron en todas las muestras. La lectura no identifica qué direcciones usan los coprocesadores. Conservamos el mapa de MATCH y restauramos el recovery F.72.

**26 de diciembre de 2026 · El margen sobre 4 GiB en QEMU**

Linux gestionó **4 197 896 KiB** con [18 páginas excluidas y dos patrones de prueba](docs/HARDWARE_VALIDATION.md#dieciocho-páginas-excluidas-en-qemu). Quedaron 3 592 KiB de margen. El observador vio accesos a las 36 páginas vecinas y ninguno a las excluidas. En el **OPPO**, [MATCH](docs/HARDWARE_VALIDATION.md#match-en-el-cph2205) sigue en **4 024 256 KiB**. Para cruzar el mismo umbral en la placa faltan 170 048 KiB y comprobar quién usa esas direcciones antes de EFI.

> **25 de diciembre de 2026 · De `PC` para `X0`** 💌
>
> *En `0x40080000` me diste la dirección de un árbol. Cuando volvimos a vernos
> en `0x19cb240f0`, me diste la de otro. Y yo, que me paso la vida saltando
> de una dirección a otra, por primera vez quise quedarme.*
>
> En QEMU, `X0` apuntó al árbol de dispositivos simulado de LK en `0x57300000` al entrar
> en EDK2 y al que preparó el cargador EFI de Linux en `0x1bfd90000` al entrar
> en el kernel. AUDIT v2 llegó a **4 024 252 KiB** con el [mismo firmware que en el OPPO](docs/HARDWARE_VALIDATION.md#el-firmware-nativo-de-audit-en-qemu).

**25 de diciembre · Antes de la primera línea.** *Cuando empecé a escribir, ya te había guardado un lugar.* 💌

El kernel de fábrica reservó 59 páginas para el árbol de dispositivos antes de encender la traza. En la PC [reconstruimos los 5 956 240 KiB del recovery](docs/HARDWARE_VALIDATION.md#páginas-gestionadas-por-el-recovery-de-fábrica) y separamos la diferencia con ColorOS a ambos lados de 4 GiB. También encontramos [104 direcciones de SSPM](docs/HARDWARE_VALIDATION.md#alcance-de-los-bloques-de-sspm) que podrían cruzar alguno de los tres tramos de RAM baja estudiados. El recovery eligió otra. El mapa de EDK2 sigue igual.

**25 de diciembre · Una cita en otra dirección.** *Llegaste 27 nombres más tarde. Cambiaste de sitio y te reconocí por las 101 líneas de tu carta.* 💌

En [seis arranques de QEMU](docs/HARDWARE_VALIDATION.md#el-orden-del-directorio-y-la-posición-del-kernel), cambiar el orden del directorio raíz reprodujo los 101 descriptores EFI de BANK y la distribución de la memoria gestionada del OPPO. Linux mantuvo **4 024 252 KiB**. En [cuatro arranques adicionales](docs/HARDWARE_VALIDATION.md#posición-del-kernel-y-memoria-retenida-con-place), PLACE ubicó el kernel y comprobó cada intervalo contra la traza de QEMU.

**25 de diciembre · De tu puño y letra.** *Reconocí 95 líneas de tu carta. En la 53 me detuve a leer más despacio.* 💌

[En el OPPO](docs/HARDWARE_VALIDATION.md#place-en-el-cph2205), Linux arrancó en la segunda reserva, en `0x1a3a00000`, y mantuvo **4 024 252 KiB**. De los 101 descriptores EFI, 95 coinciden con la segunda simulación. La entrada 53 ocupa 4 KiB en el teléfono y 12 KiB en esa simulación.

**25 de diciembre · Posdata.** *Me faltaba una página. La encontré justo donde guardo tus interrupciones favoritas.* 💌

En [ocho arranques de QEMU](docs/HARDWARE_VALIDATION.md#por-qué-cambia-una-página-antes-del-barrido) probamos dos tamaños de la tabla de interrupciones y dos posiciones de `EFI`. Con 512 identificadores y 16 nombres antes de `EFI`, la simulación reprodujo las doce filas de PLACE del OPPO, incluida la entrada 53. Linux conservó los **4 024 252 KiB**.

**25 de diciembre · El último cero.** *Me quedaba un solo byte al final de la carta. Te escribí un cero y me devolviste una página entera.* 💌

En [MATCH, dentro de QEMU](docs/HARDWARE_VALIDATION.md#el-mapa-de-efi-y-las-páginas-de-linux-con-match), cambiar la longitud del initrd en un byte dejó idénticos los 101 descriptores de EFI. Linux pasó de 4 024 252 a **4 024 256 KiB** sin tocar las reservas de hardware. [La única página que cambió](docs/HARDWARE_VALIDATION.md#páginas-que-coinciden-por-dirección) empieza en `0x1bffe5000`.

*Y me contestaste. Ciento una líneas, en el mismo orden en que te las escribí.* 💌

[En el OPPO](docs/HARDWARE_VALIDATION.md#match-en-el-cph2205), los 101 descriptores EFI coincidieron con la referencia de QEMU. Linux devolvió los 344 KiB del initrd y midió **4 024 256 KiB**. La página extra respecto a PLACE quedó por encima de 4 GiB.

**25 de diciembre · Dieciocho ventanas.** *Dejé la luz encendida en la diecisiete. Desde la dieciocho ya se veía tu casa.* 💌

[En QEMU](docs/HARDWARE_VALIDATION.md#el-umbral-de-4-gib-en-ram-baja), las 14 combinaciones de 18 franjas consecutivas de 10 MiB superaron los **4 GiB útiles** con EDK2. Con 17 siempre faltó memoria. En el OPPO seguimos en **4 024 256 KiB**, a **166,06 MiB** de ese primer hito. Falta comprobar si los coprocesadores usan esas direcciones.

**25 de diciembre · De vuelta a ti.** *Te escribí dos veces en 917 504 páginas. Linux cerró el libro y recuperó el espacio. Yo todavía me acuerdo de ti.* 💌

[BANK en el OPPO](docs/HARDWARE_VALIDATION.md#bank-en-el-cph2205) verificó **3,5 GiB** de memoria sin intercambio. De ellos, **2 530 676 KiB** estaban en direcciones a partir de 4 GiB. Al sumar la memoria libre y las listas por CPU, Linux contó **4 000 440 KiB** antes y después de la carga.

**25 de diciembre · La respuesta del OPPO.** *Me aprendí de memoria tus doce líneas.* 💌 En la [prueba física de AUDIT v2](docs/HARDWARE_VALIDATION.md#audit-v2-en-el-cph2205), Linux conservó los **3,838 GiB útiles** de SLOT. Sus 101 descriptores explican los 139 544 KiB de diferencia entre la RAM presente y la de uso general de EFI. Fastboot confirmó la restauración del recovery y el OPPO volvió a ColorOS F.72.

**3,838 GiB utilizables en el OPPO, 24 de diciembre de 2026.** [Linux ARM64 arrancado por EDK2 midió 4 024 252 KiB](docs/HARDWARE_VALIDATION.md#espacio-de-la-imagen-medido-en-el-cph2205), el **70,03 %** de la referencia de ColorOS. El tramo de 36 MiB dentro del espacio del kernel aportó **35,93 MiB útiles**. Se mantuvieron las reservas de DRAMC, SSMR, SSPM y conectividad. Se restauró el recovery original y se verificó el regreso a ColorOS F.72.

**Tabla UEFI, solo PC.** En dos arranques de QEMU, el cambio de [AUDIT v1 a v2](docs/HARDWARE_VALIDATION.md#nombre-del-firmware-durante-el-arranque-de-linux) eliminó una lectura de Linux en la dirección física cero al consultar el nombre del firmware y conservó la misma RAM utilizable. En [tres pruebas de carga](docs/HARDWARE_VALIDATION.md#asignación-de-35-gib-tras-el-arranque), Linux asignó y verificó **3,5 GiB** sin intercambio y devolvió las páginas. En el OPPO queda por comprobar el acceso a la dirección cero.

**Prueba reproducible en PC.** El [ensayo de EDK2 en QEMU](docs/HARDWARE_VALIDATION.md#repetición-de-edge-y-slot-con-edk2-en-qemu) igualó las 24 filas de las dos mediciones de Linux, incluida la ganancia de 35,93 MiB. Funciona con una descripción de memoria sintética. [Cómo repetirlo](docs/BUILD.md#repetición-de-edge-y-slot-con-edk2-en-qemu)

**Extremos del segundo banco, 24 de diciembre de 2026.** [Linux ARM64 arrancado por EDK2 midió 3 987 460 KiB](docs/HARDWARE_VALIDATION.md#dos-límites-medidos-en-el-cph2205), el **69,4 %** de la referencia de ColorOS. Los dos extremos del segundo banco aportaron 15,74 MiB útiles. La página final de DRAMC, la reserva de SSMR y los 30 tramos de conectividad quedaron protegidos. El OPPO volvió a ColorOS F.72 con el recovery original.

**Segundo banco, 15 de diciembre de 2026.** [Linux en el CPH2205 midió 3 971 340 KiB](docs/HARDWARE_VALIDATION.md#segundo-banco-medido-en-el-cph2205), el **69,1 %** de la referencia de Android. La ampliación de 256 MiB del segundo banco aportó **251,5 MiB útiles**. La franja alta conservó su tamaño y se identificaron los 8 KiB de ACPI. Se restauró el recovery original y se comprobó el regreso a ColorOS.

**Aislamiento en el OPPO, 24 de diciembre de 2026.** Las [cinco muestras en recovery](docs/HARDWARE_VALIDATION.md#aislamiento-medido-en-el-cph2205) identificaron tres comprobaciones de bus pendientes para CONN. SEC mantuvo fuera los 30 tramos de RAM baja. LK declaró libres dos intervalos independientes del segundo banco que en [QEMU](docs/HARDWARE_VALIDATION.md#dos-límites-del-segundo-banco-en-qemu) aportaron 16 120 KiB útiles a Linux.

**Límite del perfil actual.** Al mantener SSMR y las demás reservas de recovery, [el máximo teórico queda 39 100 KiB por debajo de Android](docs/HARDWARE_VALIDATION.md#límite-con-ssmr-reservado) antes de descontar el coste del sistema. El kernel de fábrica incorpora los 400 MiB de SSMR como CMA reutilizable. Su uso en otro sistema exige coordinación con el propietario.

**Reserva de video.** La [configuración del CPH2205](docs/HARDWARE_VALIDATION.md#uso-previsto-de-los-400-mib-de-ssmr) asigna 336 MiB al escenario de video dentro de los 400 MiB. En [14 arranques de QEMU](docs/HARDWARE_VALIDATION.md#ciclos-de-asignación-de-cma-en-qemu), un controlador virtual verificó la devolución y reasignación completa del área. El perfil físico conserva la reserva completa.

**Comparación con la simulación.** Los [doce arranques de Linux en QEMU](docs/HARDWARE_VALIDATION.md#segundo-banco-y-dos-reservas-temporales-en-pc) habían anticipado 255,5 MiB útiles. El OPPO obtuvo 4 MiB menos. La [prueba del control alto](docs/HARDWARE_VALIDATION.md#linux-con-los-96-mib-altos-en-el-cph2205) había alcanzado 3 713 804 KiB.

**Primer intento con los 96 MiB.** El OPPO [verificó los 96 MiB adicionales y los 310 MiB de control](docs/HARDWARE_VALIDATION.md#barrido-alto-en-el-cph2205). ACPI utilizó la última página alta después del barrido y el control del mapa detuvo la carga de Linux. La [segunda versión del ensayo](docs/HARDWARE_VALIDATION.md#reserva-alta-durante-la-carga-de-linux) conserva la franja durante la publicación de ACPI y la carga de la imagen.

**Origen de la reserva alta.** El [kernel de recovery del CPH2205](docs/HARDWARE_VALIDATION.md#reservas-del-kernel-de-recovery-en-el-cph2205) solicitó los 96 MiB anteriores a SSMR para los metadatos de las páginas. El mismo arranque por recovery confirmó las seis asignaciones dinámicas y registró 5 956 240 KiB en Linux con el inicio mínimo. En [QEMU con EFI](docs/HARDWARE_VALIDATION.md#los-96-mib-anteriores-a-ssmr), exponer la franja aumentó la RAM utilizable en 98 112 KiB.

**Control de 31 franjas del 14 de diciembre.** Linux ARM64 arrancó desde microSD por EFI y ACPI y midió **3 617 740 KiB en `MemTotal`**, el 63,0 % de los 5 746 096 KiB de Android de fábrica. El mapa EFI aportó 3 807 364 KiB de RAM de propósito general. El aumento respecto al [arranque de control](docs/HARDWARE_VALIDATION.md#mapa-efi-y-memtotal-en-el-mismo-arranque) fue de 303,4 MiB útiles. [Resultados de la placa y controles de QEMU](docs/HARDWARE_VALIDATION.md#entrega-de-las-31-franjas-a-linux)

**RAM en el OPPO, 8 de diciembre de 2026.** SEC leyó los dos rangos físicos que suman 6 GiB. El inventario mostró 14 bloques libres de LK, 23 reservas de propietarios y seis solicitudes dinámicas. Los valores reproducen el análisis en PC y QEMU ARM64. Después, el asignador UEFI entregó dos páginas de 4 KiB, una por debajo y otra por encima de 4 GiB. El OPPO mostró `RAM PAGE RESULT=PASS` tras verificar los patrones y liberar ambas. [Prueba de dos páginas](docs/HARDWARE_VALIDATION.md#laboratorio-de-dos-páginas-en-dxe)

**RAM en el OPPO, 11 de diciembre de 2026.** El barrido físico de DXE verificó y liberó **3,246 GiB** en dos pasadas, con 786 392 KiB por debajo de 4 GiB y 2 617 068 KiB por encima. Otras páginas ya ocupadas del plan sumaron 4 372 KiB. El análisis posterior delimitó cinco tramos adicionales de la captura histórica que suman 10 248 KiB. El OPPO verificó otros 5 880 KiB bajos en esos tramos. El total físico de ambos barridos asciende a **3,251 GiB**. En otro arranque, SEC identificó **5,019 GiB candidatos** en el mapa de LK, incluidas las páginas ya verificadas. [Inventario de LK en el teléfono](docs/HARDWARE_VALIDATION.md#ubicación-de-las-seis-solicitudes-de-linux) · [Contadores y fotografías del OPPO](docs/HARDWARE_VALIDATION.md#cinco-intervalos-fuera-de-las-reservas-dinámicas)

**RAM en el OPPO, 14 de diciembre de 2026.** El primer [barrido aislado](docs/HARDWARE_VALIDATION.md#barrido-aislado-de-las-31-franjas) dejó fuera 4 376 KiB ocupados. En la prueba conjunta, `RAM TAILS PASS` confirmó la verificación y liberación de los **310 MiB completos** antes de iniciar Linux. Los 400 MiB de SSMR permanecieron reservados. La ampliación se limita al [perfil de diagnóstico de Linux](docs/BUILD.md#medición-de-las-31-franjas-en-linux).

**Inventario de RAM baja en el OPPO, 14 de diciembre de 2026.** SEC obtuvo `LK SSPM PROFILE=SUCCESS` y confirmó que LK declaraba libres los 512 MiB de la zona estudiada. De ellos, 143 304 KiB cumplen el criterio del grupo inicial y 322 372 KiB el del conjunto completo, que incluye al primero. El ensayo sólo leyó las tablas. Falta descartar que el coprocesador SSPM ya use alguna página. [Lectura física y límites](docs/HARDWARE_VALIDATION.md#inventario-de-sspm-y-perfil-de-recovery)

**Simulación de RAM baja en QEMU.** Con 7 GiB virtuales, Linux ganó 143 020 KiB de `MemTotal` al exponer 28 intervalos y 321 728 KiB al exponer los 63. El firmware del OPPO mantiene estas páginas fuera de su mapa de RAM utilizable. [Comparación de los tres arranques virtuales](docs/HARDWARE_VALIDATION.md#simulación-de-28-y-63-intervalos-en-ram-baja)

**Ampliación de 30 franjas en QEMU.** En dos tamaños de máquina virtual, Linux ganó 182 040 KiB al ampliar las franjas y 503 768 KiB en total al incluir también los 63 intervalos anteriores. La nueva pantalla permite contrastar las reservas de arranque con el mapa EFI y la RAM que Linux administra. Se mantienen los **3 617 740 KiB** medidos en el teléfono. [Resultados y límites de la simulación](docs/HARDWARE_VALIDATION.md#ampliación-de-30-franjas-en-qemu)

**Segunda medición física de las 31 franjas, 14 de diciembre.** El CPH2205 repitió los 3 617 740 KiB utilizables. Se confirmaron el MiB fijo de SSPM, la ausencia de descriptores en los 512 MiB estudiados y la reserva alta de 400 MiB de SSMR. Los contadores de arranque permiten conciliar los 189 624 KiB que separan EFI de `MemTotal`. [Cálculo y límites de la prueba](docs/HARDWARE_VALIDATION.md#cuenta-de-ram-en-el-cph2205)

**Reservas de conectividad y coprocesadores.** En PC se contrastaron los registros de recovery con las solicitudes de Wi-Fi, conectividad, ADSP y SCP. El inventario de SEC ya distingue 182 400 KiB candidatos de las franjas entregadas a Linux. La actividad autónoma de esos dispositivos sigue pendiente de verificación. [Pruebas con capturas y límites](docs/HARDWARE_VALIDATION.md#inventario-de-conectividad-y-coprocesadores)

**Resultado físico del 8 de diciembre de 2026.** El núcleo de arranque respondió.
La prueba del primer secundario, afinidad `0x100`, agotó su plazo. Se restauró el
recovery original y se verificó Android por ADB. [Foto y resultados](docs/HARDWARE_VALIDATION.md)

**Estado, 18 de octubre de 2026: UEFI Interactive Shell v2.2 llegó al prompt
`Shell>` en el OPPO, con entrada ARM64, SEC, GOP y BDS propios y núcleo/Shell
de la dependencia base EDK2, sin BootShim ni kernel Linux en el candidato.
El séptimo intento quedó documentado mediante fotografía del propietario.
Volvió automáticamente a Android; ADB verificó arranque completo y después
se restauró recovery original, con batería al 100 %. La entrada de usuario,
ejecución de comandos y la opción del menú Fastbootd siguen pendientes.**

El lector microSD propio ya abrió `BOOTAA64.EFI` desde la tarjeta en EDK2 y leyó
un prefijo ARM64 UEFI válido de 4096 bytes, tras habilitar VMC/VMCH a 3,0 V.
La foto del intento 16 y el regreso a Android están documentados en
[docs/MICROSD.md](docs/MICROSD.md#encendido-vmcvmch-16-lectura-física-de-la-microsd-conseguida).
El intento 21 hizo legible la pantalla de recuperación de Windows Boot Manager
al ajustar la opacidad antes del apagado. Muestra `0xc0000017`: memoria insuficiente
para crear el ramdisk. EDK2 aún entrega un pool inicial de solo 64 MiB, con
52 MiB convencionales libres antes de entrar al cargador. El plan opcional de
RAM adicional respeta las reservas del handoff; el intento 25 confirmó
2100 MiB convencionales libres antes de entrar al cargador y mostró un nuevo
error de Windows, `0xc0000225`. WinPE y el kernel siguen sin arranque verificado.
Las dos fotos, el diagnóstico y la restauración
del recovery original están documentados en [el intento 21](docs/MICROSD.md#diagnóstico-de-opacidad-21).

El intento 24 verificó lectura SD de cuatro bits a 13 MHz: 16 MiB del WIM a
1141 KiB/s, con huella coincidente con Android. Esa variante no lanzó Windows.
La foto, los límites de la medición y la restauración del recovery están en
[el benchmark físico](docs/MICROSD.md#lectura-sd-de-cuatro-bits-24-verificada-en-el-teléfono).
El [intento combinado 25](docs/MICROSD.md#combinación-de-lectura-rápida-y-ram-adicional-25-nuevo-error-de-windows)
documenta el nuevo error y el regreso a Android con recovery original restaurado.
El [intento 26 con contadores](docs/MICROSD.md#reset-de-sd-y-contadores-del-cargador-26-resultado-físico)
mantiene `0xc0000225`: contabiliza 540 MiB de lecturas correctas, sin errores
de Block I/O ni resets registrados durante el cargador. Ese total incluye
posibles relecturas y no prueba la integridad del WIM completo.

El [observador ACPI/GICv3 del intento 28](docs/ACPI.md#resultado-físico-del-intento-28)
identificó físicamente las ocho afinidades CPU y sus redistributors, sin escribir
registros GIC ni instalar tablas. Android volvió a arrancar y el recovery original
quedó restaurado, con batería al 100 %.
El [intento 30](docs/ACPI.md#resultado-físico-del-intento-30) instaló seis tablas
ACPI propias y verificó memoria reclaim, publicación del RSDP y lectura posterior:
1528 bytes en una página. Android y la restauración del recovery original se
comprobaron después, con batería al 100 %. WinPE sigue pendiente.
La [sonda CPU/PSCI del 31](docs/ACPI.md#resultado-físico-del-intento-31) observó
EL1, SRE habilitado y PSCI 1.0: anuncia CPU_ON64 y reporta CPU0 ON y CPU1–7 OFF.
Volvió sola a Android y se restauró el recovery original; no se ejecutó CPU_ON.
La [variante combinada 32](docs/ACPI.md#resultado-físico-del-intento-32) llegó a
una pantalla de parada de Windows con `SYSTEM_PTE_MISUSE`, después de validar
CPU y publicar ACPI antes del intento SD. El propietario confirmó reinicio
automático a Android; se restauró el recovery original con batería al 99 %.
El arranque completo de WinPE y la causa concreta del bugcheck siguen pendientes.
El [diagnóstico 33](docs/MICROSD.md) conservó ese firmware y usó una copia privada
del WIM con opciones para mostrar parámetros de parada y desactivar el reinicio
automático.
Las fotos confirman `IO1_INITIALIZATION_FAILED` y pantalla detenida; el icono de
carga fue informado sin foto. El cambio de código no demuestra la corrección
del fallo anterior, y WinPE aún no completó el arranque.
Se restauraron el recovery y el WIM originales, con Android comprobado al 100 %.

La [inspección de PC del 34](evidence/winpe-io-inspection-34.json) comprobó
presencia y arquitectura ARM64 de los 54 controladores de arranque del WIM.
El original y la copia diagnóstica fallaron con `IRQL_NOT_LESS_OR_EQUAL` en
una VM genérica; esa comparación no identifica la causa del `IO1` del OPPO.
La [referencia oficial del 35](docs/MICROSD.md#referencia-oficial-de-winpe-arm64-35)
ejecutó `ver` en una VM genérica configurada en EL1 con SMC. En el OPPO, con el
mismo firmware nativo anterior y el nuevo medio, las fotos muestran el logo de
Windows y después `IRQL_NOT_LESS_OR_EQUAL`, con `ntoskrnl.exe` indicado en pantalla.
No hay parámetros ni pila física para atribuir la causa. Se usaron los botones
para volver a Android; se restauraron recovery y los 681 archivos originales
del medio, con batería final al 100 %. WinPE utilizable en el OPPO sigue pendiente.

La [sonda de pantalla 36](docs/DISPLAY_HANDOFF.md) identificó dos superficies
activas y volvió a Android; se restauró el recovery. La limpieza condicionada
de la capa heredada pasó modelos de PC y compiló para la variante 37.
En la [prueba física 37](evidence/display-clean-boot-lab-37-validation.json),
Orange State persistió y Windows mostró `SYSTEM_PTE_MISUSE`, sin parámetros
numéricos capturados. No se comprobó si ocurrió la escritura condicionada.
El [diagnóstico del 38](evidence/winpe-reference-parameters-lab-38-validation.json)
volvió a `SYSTEM_PTE_MISUSE`; las filas hexadecimales quedaron parcialmente
ocultas. Se restauró el recovery original y se verificó Android al 100 %.
La sesión quedó en pausa a petición del propietario; la microSD conserva
la copia diagnóstica activa y sus archivos originales respaldados.

Una prueba anterior de recovery terminó en un retorno repetido al recovery, con
fallos al abrir las claves de cifrado de datos. El recovery original se restauró
y su lectura completa se verificó. Android volvió a arrancar tras un
restablecimiento autorizado por el propietario; se verificaron arranque completo,
28 % de batería cargando y bootloader desbloqueado. Los diagnósticos que retienen
el ramdisk del fabricante siguen suspendidos. El diagnóstico mínimo posterior
usa un PID 1 propio y no inicia esos servicios: capturó el FDT, iomem y framebuffer,
volvió a Android y se restauró de nuevo el recovery original, con 46 % de batería.
Véase
[docs/RECOVERY_DIAGNOSTICS.md](docs/RECOVERY_DIAGNOSTICS.md).

| Componente | Estado comprobado |
| --- | --- |
| Modelo y plataforma | CPH2205 / OP4F43L1 / proyecto 20295 / MT6779 |
| Android de referencia | Android 13, ColorOS F.72, México libre NV7B |
| Configuración del recovery original | ARM64; `CONFIG_KEXEC` desactivado |
| Firmware integrado MT6779 | Shell v2.2 inicializada hasta el prompt; regreso automático a Android y restauración de recovery original comprobados |
| Entrada ARM64 propia | QEMU EL1/EL2; franja verde de SEC observada en el OPPO y regreso a Android; registros de entrada aún sin medir |
| GIC, UART y watchdog | Direcciones extraídas del DTB original; GICv3 y ocho asociaciones CPU/GICR observados físicamente en el intento 28; entrega de interrupciones pendiente |
| ACPI | Seis tablas originales instaladas y comprobadas físicamente: memoria reclaim, RSDP y lectura posterior correctos (30); uso por el OS pendiente |
| CPU/PSCI nativo | EL1, SRE=1 y PSCI 1.0 observados (31); CPU_ON64 anunciado y CPU0 ON/CPU1–7 OFF. El diagnóstico posterior agotó el plazo en la afinidad 0x100 |
| UFS | Android enumera tres LU. En QEMU, el transporte propio enumeró dos LU, rechazó escrituras y ejecutó una aplicación EFI desde GPT/FAT. Enlace de placa pendiente. |
| USB host | En QEMU, un teclado manejó la Shell detrás de un hub, se recibió movimiento del ratón y se lanzó una aplicación desde almacenamiento USB. Rol host y VBUS del OPPO pendientes. |
| RAM y framebuffer bajo Linux | 6 GiB; 1080 × 2400, stride 4352; captura física verificada. SEC y primer mapa MMU observados; orden nativo rojo=16/azul=0 contrastado con fotos |
| Pantalla y entrada para la Shell | Encabezado, mapa FS0 de firmware y prompt visibles; entrada física y comandos sin validar |
| GOP y framebuffer propios | BLT comprobados con sanitizadores; consola gráfica UEFI mostrando la Shell en el OPPO |
| Lector FDT propio en C | Comprobado con sanitizadores y captura; la prueba nativa alcanzó su validación de handoff y plan |
| Interpretación de la entrega de LK | C propio; reservas fijas, dinámicas, vacías e incompletas diferenciadas; primera política comprobada en PC |
| Primer plan de memoria propio | HOBs, cambio de pila y MMU/cachés alcanzados por la prueba corta; mapa de RAM completo pendiente |
| Arranque temporal con `fastboot boot` | Transferencia completada; fallo de LK y retorno a Android; sin ejecución de RAM demostrada |
| Opción adicional en el menú de Fastbootd | Diseño propuesto; sin implementar |
| microSD y cargador ARM64 | FAT, carga EFI y WinPE desde la tarjeta física. Lectura a cuatro bits, 48 MHz y DMA en UEFI. Windows 11 mostró el escritorio con el lector propio. Falta medir la lectura de la tarjeta desde una aplicación de Windows |
| WinPE ARM64 | Panel y franja de consola visibles. 4 220 592 KiB físicos, `WPEINIT=0` y versión automática 10.0.26100.1. Falta entrada real |
| Logo original y BGRT | Extractor y biblioteca comprobados en PC; presentación del logo en UEFI y Windows pendiente |

Los respaldos de Android y la recuperación MediaTek ya se obtuvieron durante el
trabajo previo. Se mantienen fuera de este repositorio. El propietario fijó
**20 % como batería mínima** para operar sobre el teléfono; las herramientas
comprueban el nivel y detienen la operación si es inferior o no puede leerse.

## Objetivo inicial de la primera implementación

Identificar una entrada de arranque y un mapa de memoria válidos, producir una
imagen de diagnóstico específica para este hardware y observar su ejecución.
Después se incorporarán consola, Shell e integración con el recovery.

La entrada ARM64 y los controladores específicos serán código original del
proyecto o código del propietario con autoría comprobada. No se usará BootShim
ni se incorporarán implementaciones de terceros adicionales al núcleo EDK2.
Véase [docs/ORIGIN.md](docs/ORIGIN.md).

El trabajo [Moto G20 EDK2 UEFI](https://github.com/h0nda1337/Moto-G20_EDK2_UEFI)
aporta experiencia y componentes genéricos. Su plataforma Unisoc requiere otras
direcciones y otros controladores; sus imágenes no son imágenes para este OPPO.

## Herramientas disponibles

La herramienta inicial inspecciona una imagen Android de arranque o recovery ya
respaldada. Solo lee el archivo y escribe un resumen con campos públicos de
configuración; no utiliza ADB ni Fastboot.

```console
python scripts/inspect_boot.py /ruta/al/recovery.bin --output evidence/recovery-kernel.json
```

El resumen publicado está en [evidence/recovery-kernel.json](evidence/recovery-kernel.json).
El [inventario del DTB](evidence/stock-platform.json) identifica ocho CPU,
GICv3, UART y watchdog. Es el DTB base del firmware: no contiene el mapa final
de RAM ni permite deducir el framebuffer del arranque.

`OppoReno5LitePkg/` contiene la primera biblioteca de plataforma y metadatos EDK2.
Describe registros del SoC y valida propuestas de región de carga, rechazando
mapas no verificados, desbordamientos y solapamientos con regiones reservadas.
Compila como objeto ARM64; no constituye una imagen arrancable ni inicializa
todavía el hardware. Véase [docs/BUILD.md](docs/BUILD.md).

El primer firmware integrado enlaza la SEC, GOP, servicios iniciales y BDS
propios con el núcleo DXE y la Shell de EDK2. Las pruebas QEMU de la entrada
continúan usando una rutina C de prueba; no ejecutan ese firmware completo.
Las imágenes permanecen privadas; siete candidatos integrados ya se probaron
mediante la partición recovery y después se restauró su original. Aún no hay
controladores de teclado o USB nativo validados. Los resultados del lector microSD propio se
detallan en [docs/MICROSD.md](docs/MICROSD.md).
El séptimo llegó al prompt y volvió solo a
Android. El retorno automático está observado; su plazo nativo y la ruta exacta
de reset todavía no están identificados.
Véanse [docs/NATIVE_ENTRY.md](docs/NATIVE_ENTRY.md) y
[docs/NATIVE_FIRMWARE.md](docs/NATIVE_FIRMWARE.md).

La planificación y fuentes están en [docs/ROADMAP.md](docs/ROADMAP.md) y
[docs/RESEARCH.md](docs/RESEARCH.md).

## Resultado de las primeras pruebas físicas

Android bloqueó la lectura del árbol activo, `/proc/iomem` y los atributos de
framebuffer. Se continuó con los respaldos, sin considerar válidas esas lecturas.

Las pruebas de `fastboot boot` con boot y recovery originales completaron la
transferencia, pero USB se desconectó antes del acuse de arranque. Tras la prueba
del recovery, el propietario observó un reinicio automático a Android, y las
propiedades de arranque registraron `lk_crash`. No se demostró el arranque del
recovery desde RAM. Android volvió a arrancar y conservó el estado desbloqueado.
Estas pruebas no enviaron comandos de flasheo, borrado, bloqueo ni desbloqueo.
El detalle filtrado está en [evidence/stock-ram-recovery-probe.json](evidence/stock-ram-recovery-probe.json).

Después se probaron dos ramdisks de diagnóstico escribiendo únicamente recovery.
La entrada directa al segundo candidato fue seguida por el fallo de Android.
Los registros muestran que el proceso de recovery actualizó archivos de claves;
que el script añadido solo escriba en `/tmp` no convierte al recovery completo
en una herramienta de solo lectura. No se obtuvo un inventario válido de RAM o
framebuffer en esas pruebas. Más tarde, el PID 1 mínimo propio sí se ejecutó y
transfirió las cuatro observaciones por USB. El framebuffer activo coincide con
el tag nativo de LK y su reserva, aunque contradice las propiedades divididas del
árbol. Se conservan ambas descripciones; el análisis no convierte ninguna en una
configuración GOP ya validada. Los resultados filtrados están en
[evidence/runtime-linux-observations.json](evidence/runtime-linux-observations.json).

La primera prueba de SEC nativa falló en LK porque el FD se había empaquetado
sin gzip. Tras corregir ese transporte, el propietario vio la franja verde de
la SEC propia y el retorno automático a Android. ADB confirmó arranque completo
y motivo `reboot`; no se midió el intervalo ni se confirmó de forma concluyente
la ruta PSCI de reset. Esta variante termina antes de HOBs, MMU, DXE y Shell.
Véase [evidence/native-entry-probe-validation.json](evidence/native-entry-probe-validation.json).

La prueba corta siguiente mostró tres franjas después de crear HOBs, cambiar
de pila y comprobar MMU/cachés activas, y regresó a Android. El azul esperado
se observó rojo: falta confirmar los canales del framebuffer antes de Linux.
Véase [evidence/native-mmu-probe-validation.json](evidence/native-mmu-probe-validation.json).

El primer intento integrado se detuvo en las tres franjas de SEC, ahora con
azul correcto, sin evidencia de BDS ni Shell. No reinició automáticamente en
142 segundos; volvió a Android mediante reinicio físico y se restauró recovery.
Las fotografías solicitadas por el propietario se encuentran en
[docs/NATIVE_FIRMWARE.md](docs/NATIVE_FIRMWARE.md#laboratorio-dxeshell).

El siguiente diagnóstico añade un registro de texto propio a SEC y al núcleo
DXE, con glifos originales y una página reservada para conservar el cursor.
Compiló para ARM64 y pasó las pruebas de PC con sanitizadores; esos resultados
se registran en [la evidencia de PC](evidence/native-display-log-host-validation.json).
El registro de diagnóstico por sí solo no constituye una consola UEFI ni Shell.
En el segundo intento integrado sí se observó el núcleo DXE y su assert por
protocolos ausentes. La foto y el ciclo de dependencia PCD identificado en el
FD están en [el diagnóstico físico](docs/NATIVE_FIRMWARE.md#ejecución-física-del-diagnóstico-de-texto).
Tras corregir PCD se cargaron controladores y quedó únicamente `Capsule` ausente.
La tercera foto y el siguiente ajuste runtime, verificado todavía en PC, están
en [el tercer intento](docs/NATIVE_FIRMWARE.md#tercer-intento-pcd-corregido-y-cápsulas-pendientes).
El cuarto alcanzó la carga y entrada de `Shell.efi`, que devolvió
`EFI_UNSUPPORTED`. Su foto, el requisito HII corregido y el diagnóstico adicional
del BDS están en [el cuarto intento](docs/NATIVE_FIRMWARE.md#cuarto-intento-carga-de-shell-y-rechazo-unsupported).

## Logo de OPPO durante el arranque de Windows

Se extrajo localmente el logotipo del firmware propio, separando la marca OPPO
del texto inferior de Android. `OppoBgrtLib` valida ese BMP y prepara una tabla
BGRT con checksum correcto y estado inicial «no mostrado». Las pruebas y la
compilación ARM64 no equivalen a mostrar el logo desde UEFI. Faltan GOP, la
instalación de la tabla y la validación con Windows; los gráficos del fabricante
se conservan fuera de Git. Véase [docs/LOGO_BGRT.md](docs/LOGO_BGRT.md).

## Contribuciones

- **[@h0nda1337](https://github.com/h0nda1337)** dirige el proyecto y realiza las pruebas físicas en el OPPO Reno5 Lite.
- **[OpenAI Codex](https://openai.com/codex/)** participa como asistente de IA en el desarrollo del firmware, la simulación, las pruebas automatizadas y la documentación.

## Publicación de avances

Se solicitó revisar y publicar diariamente los cambios verificados. El estado
de las pruebas debe distinguir siempre inspección, compilación y ejecución física.
Se publicarán fuentes, herramientas y documentación revisadas. Los días sin
cambios publicables no requieren commits vacíos. Véase [docs/PUBLISHING.md](docs/PUBLISHING.md).

## Licencias

El firmware y las herramientas originales usan BSD-2-Clause, salvo el [adaptador de QEMU](scripts/qemu-hardware/native-ram/oppo-ram.inc), que usa GPL-2.0-or-later. La biblioteca utiliza cabeceras EDK2 externas. Las referencias inspeccionadas y
sus revisiones están en [evidence/dependencies.json](evidence/dependencies.json).
Las fuentes descargadas, los binarios y los respaldos no están incluidos en Git.
Las incorporaciones futuras deben conservar sus licencias y atribuciones originales.

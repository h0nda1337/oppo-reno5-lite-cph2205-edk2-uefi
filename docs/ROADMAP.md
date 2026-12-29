# Roadmap del OPPO Reno5 Lite CPH2205

**Prioridad tras el [intento 46](WINDOWS11.md).** Comprobar que Windows pueda leer un archivo conocido de la microSD después de salir de los servicios de arranque de UEFI. Mantener [WinPE](#winpe-y-windows-arm64) para aislar la lectura del disco de sistema. La optimización de MSDC1 queda en pausa tras [BURST con DMA](MICROSD.md#burst-con-recepción-dma-a-48-mhz). Conservar cuatro bits a 13 MHz como referencia. La fase 1 sigue abierta. La RAM sigue en pausa tras [GRAIN en el teléfono](HARDWARE_VALIDATION.md#grain-en-el-cph2205), con 4 199 936 KiB gestionados por Linux y 1 546 160 KiB pendientes para igualar la referencia de ColorOS.

## Fase 1 · Consolidación de UEFI

| Orden | Trabajo | Evidencia necesaria para cerrar el componente |
| --- | --- | --- |
| 1. RAM | Reconstruir por intervalo los 6 GiB instalados con LK, FDT y capturas Android. Seguir las direcciones físicas de 64 bits a través de los HOB de recursos y asignación, GCD, tablas MMU y `GetMemoryMap()`. Resolver reservas fijas y dinámicas de TEE, módem, framebuffer y firmware, además del FDT, imagen y pila en uso. | Conciliar mapas por rango y atributos de caché en el mismo arranque. Asignar páginas autorizadas por debajo y por encima de 4 GiB, verificar patrones, liberarlas y medir los bytes convencionales disponibles. Conservar huecos y propietarios. |
| 2. CPU | Validar los seis Cortex-A55 y dos Cortex-A75 contra MPIDR, MIDR y los ocho redistribuidores GICv3. Confirmar versión y conducto PSCI del equipo. Ejercitar `CPU_ON64`, código ARM64 independiente, intercambio entre cachés, sincronización, interrupciones y temporizadores. Investigar las frecuencias de fábrica, DVFS y gestión de energía. | Para cada secundario, registrar entrada, respuesta y `CPU_OFF` verificado por afinidad. Comprobar el estado de entrega al SO y la descripción de los ocho núcleos. Preservar límites de frecuencia, protección térmica y regulación originales. |
| 3. ACPI y arquitectura | Revisar FADT, MADT, GTDT, DSDT y las demás tablas aplicables contra el mapa real, topología, dispositivos y forma de invocar PSCI. Contrastar los bugchecks ya capturados con los mapas y registros del mismo intento. | Validar tablas y AML en PC. En hardware, probar entrega de interrupciones GICv3, temporizadores ARM, `ExitBootServices()` y servicios runtime desde una aplicación EFI de diagnóstico. La comprobación posterior con Windows queda diferida. |
| 4. UFS | Contrastar el kernel original de OPPO y el FDT con el controlador activo. Resolver MMIO, clocks, PHY, resets, alimentación, IRQ, DMA y coherencia antes de inicializar el hardware. Enumerar LU normales, capacidades, modos de enlace negociados y velocidades soportadas. | Lecturas repetibles mediante Block I/O y Disk I/O, validación de GPT y de sistemas de archivos compatibles, apertura y ejecución de una aplicación EFI de prueba cuando exista un volumen adecuado. Acceso de solo lectura a UFS. Preservar particiones Android, datos y regiones protegidas. |
| 5. USB | Resolver el cambio de rol, el suministro de VBUS y los límites eléctricos del puerto. Integrar el host y los controladores genéricos de almacenamiento e HID. Verificar DMA, coherencia, interrupciones y velocidad negociada en el CPH2205. | Enumerar directamente y mediante hubs alimentados por el bus y con fuente externa. Escribir un comando real en la Shell con teclado, recibir movimiento del ratón, leer almacenamiento y ejecutar una aplicación EFI o cargador. Repetir la lectura microSD funcional. |

**Objetivo de RAM para el SO.** Alcanzar en el sistema arrancado mediante EDK2 los **5 746 096 KiB (5,480 GiB)** de RAM utilizable que Android de fábrica reportó en `MemTotal`. Para cerrar la fase, registrar en el CPH2205 el mapa EFI aceptado al salir de los servicios de arranque y el total físico utilizable que reconozca el sistema arrancado mediante EDK2. Comparar ambas medidas con la referencia y atribuir las diferencias a propietarios, reservas y memoria del propio SO. [Desglose de los 6 GiB](HARDWARE_VALIDATION.md#ram-para-el-sistema-operativo)

**ColorOS F.72, 24 de diciembre de 2026.** Tres lecturas de [las zonas de Android](HARDWARE_VALIDATION.md#zonas-de-coloros-en-el-cph2205) sumaron 5 746 100 KiB gestionados. Es una página por encima del objetivo histórico. La diferencia de `MemTotal` entre recovery y ColorOS se reparte en 94 400 KiB de páginas presentes por debajo de 4 GiB y 115 740 KiB de diferencia en las páginas presentes sin gestionar. El [recuento del recovery por dirección](HARDWARE_VALIDATION.md#páginas-gestionadas-por-el-recovery-de-fábrica) sitúa el 25 de diciembre la diferencia de memoria gestionada en +214 212 KiB abajo de 4 GiB y −4 072 KiB arriba. Falta ubicar los huecos de ColorOS y demostrar la titularidad de cada tramo antes de ampliar el mapa.

**Avance físico de SLOT, 24 de diciembre de 2026.** El [espacio de la imagen ARM64](HARDWARE_VALIDATION.md#espacio-de-la-imagen-medido-en-el-cph2205) aportó 36 864 KiB a EFI y 36 792 KiB a Linux. El OPPO midió **4 024 252 KiB** utilizables. Para alcanzar la referencia faltaban **1 721 844 KiB**, con 1 525 272 KiB de diferencia entre Android y EFI y 196 572 KiB entre EFI y Linux. El perfil conserva la exclusión de SSPM, SSMR y los 30 tramos de conectividad.

**Verificación en la PC, 24 de diciembre.** En el [cruce de EFI, Linux y TCG](HARDWARE_VALIDATION.md#orden-y-uso-de-las-páginas-en-linux), Linux gestionó 679 732 de los 730 900 KiB probados por DXE y retuvo 51 168 KiB. Los dos arranques de QEMU identificaron las mismas reservas. Cada proceso usó 917 504 páginas físicas distintas, entre ellas los 36 MiB de SLOT, los 256 MiB del segundo banco y las 31 franjas completas.

**AUDIT v2 en la placa, 25 de diciembre de 2026.** El [mapa final de 101 descriptores](HARDWARE_VALIDATION.md#audit-v2-en-el-cph2205) pasó las comprobaciones de Linux con 4 220 824 KiB de EFI general y 4 024 252 KiB utilizables. Las reservas fijas WB, el runtime y ACPI explican la diferencia entre EFI y las páginas presentes.

**Comparación con el mismo firmware, 25 de diciembre.** Los [ocho arranques de control y cuatro de formatos de tarjeta](HARDWARE_VALIDATION.md#el-firmware-nativo-de-audit-en-qemu) en QEMU incluyeron seis entradas en Linux y seis rechazos. En la placa, el mapa tiene cuatro descriptores más y hay 8 KiB convencionales menos antes de iniciar la imagen. El formato de los cuatro discos virtuales ensayados no explicó la diferencia. BANK identificó los tipos que explican los cuatro descriptores adicionales.

**Carga física del 25 de diciembre.** [BANK en el CPH2205](HARDWARE_VALIDATION.md#bank-en-el-cph2205) verificó 3,5 GiB con dos patrones, incluidos 2 530 676 KiB en direcciones desde 4 GiB. El saldo de memoria libre, incluidas las listas por CPU, volvió al valor inicial. En ese arranque faltaban 1 721 844 KiB útiles para alcanzar los 5 746 096 KiB de ColorOS.

**Colocación del kernel, 25 de diciembre.** En [seis arranques virtuales](HARDWARE_VALIDATION.md#el-orden-del-directorio-y-la-posición-del-kernel) cambió el orden de búsqueda de `EFI`. La reubicación de Linux reprodujo el reparto de los 101 descriptores y los 62 784 KiB gestionados en `GAP` del OPPO. [PLACE en el teléfono](HARDWARE_VALIDATION.md#place-en-el-cph2205) confirmó las direcciones del kernel y el reparto de los 4 024 252 KiB útiles. En [ocho arranques de QEMU](HARDWARE_VALIDATION.md#por-qué-cambia-una-página-antes-del-barrido) se identificó la página adicional que ocupa la tabla de interrupciones en el modelo de 512 identificadores. Con 16 entradas antes de `EFI` coincidieron las doce filas de PLACE. En [ocho arranques de MATCH](HARDWARE_VALIDATION.md#el-mapa-de-efi-y-las-páginas-de-linux-con-match) se comprobó la referencia entrada por entrada. Linux recuperó 4 KiB al completar la última página del initrd. En [otros cuatro arranques simulados](HARDWARE_VALIDATION.md#páginas-que-coinciden-por-dirección) se localizaron la última página del initrd y los nueve bordes reservados fuera de la memoria presente. [MATCH en el teléfono](HARDWARE_VALIDATION.md#match-en-el-cph2205) confirmó las 101 entradas en orden y midió **4 024 256 KiB**, 4 KiB más que PLACE. Faltan **1 721 840 KiB** para la referencia. La prioridad sigue siendo identificar los propietarios de la memoria excluida.

**Contraste de direcciones en QEMU, 25 de diciembre.** [PLACE](HARDWARE_VALIDATION.md#posición-del-kernel-y-memoria-retenida-con-place) comprobó las dos ubicaciones de Linux y cada uno de los 97 y 101 descriptores en cuatro arranques virtuales. Las dos configuraciones retuvieron 196 572 KiB entre EFI general y `MemTotal`.

**Umbral intermedio de 4 GiB, 25 de diciembre.** A MATCH le faltan 170 048 KiB para ese hito. En [dos series de QEMU](HARDWARE_VALIDATION.md#el-umbral-de-4-gib-en-ram-baja), 18 franjas consecutivas de 10 MiB bastaron en las 14 posiciones simuladas. El margen mínimo con EDK2 fue de 1 620 KiB. La prueba de 31 franjas chocó con una página de servicios de arranque y se detuvo. Comprobar el uso previo por SSPM, ADSP y SSMR antes de considerar los intervalos en la placa. Se mantiene el objetivo de 5 746 096 KiB.

**Separación de franjas, 26 de diciembre.** [En QEMU](HARDWARE_VALIDATION.md#dieciocho-páginas-excluidas-en-qemu) se mantuvieron apartadas 18 páginas y se comprobaron los 915 148 KiB del barrido ampliado. Quedaron 3 592 KiB sobre 4 GiB. En el recovery F.72 histórico los 36 fragmentos eran memoria gestionada. Todavía hay que aclarar el uso anterior a EFI por los coprocesadores. El mapa físico sigue igual.

**Indicadores del 26 de diciembre.** Las [257 muestras de SPM en el OPPO](HARDWARE_VALIDATION.md#indicadores-de-spm-en-sec) mantuvieron el bit de estado de SSPM a uno y la máscara de fallo de aislamiento en `0x70`. El siguiente paso es identificar direcciones y propietarios antes de ceder páginas a Linux. La lectura conserva las exclusiones.

**Carga de 4 GiB en QEMU, 26 de diciembre.** [El proceso de prueba](HARDWARE_VALIDATION.md#cuatro-gib-en-un-proceso-de-linux) verificó dos patrones en 1 048 576 páginas, con `MemAvailable` a cero tras la segunda pasada. Se usó el límite de 101 entradas del plan virtual. La ampliación de 296 844 KiB depende de que ningún consumidor anterior a EFI esté usando esas direcciones. Los [indicadores de SPM](HARDWARE_VALIDATION.md#indicadores-de-spm-en-sec) mantienen abierta esa cuestión en la placa.

**Alcance de SLOT.** Los [registros históricos del módem](HARDWARE_VALIDATION.md#memoria-del-módem-en-dos-modos-de-arranque) revelan una superposición de 77 376 KiB entre las franjas de recovery y la parte de MD1 sin devolución registrada en dos inicios de Android. Se conserva el requisito de modo recovery y cabeceras vacías. El aislamiento de conectividad sigue pendiente.

**Simulación de la entrega de memoria.** Las [tablas de EL1 y EL2](HARDWARE_VALIDATION.md#tablas-de-traducción-en-el1-y-el2) coincidieron en 7 042 traducciones con AUDIT v2. Por separado, el [ensayo bajo carga](HARDWARE_VALIDATION.md#migración-de-memoria-bajo-carga-en-qemu) permitió que Linux trasladara datos de un proceso y entregara 400 MiB a un consumidor virtual. Validar la propiedad de la memoria en el OPPO sigue pendiente.

**Presupuesto de DMA del 25 de diciembre.** En [30 arranques sin disco en QEMU](HARDWARE_VALIDATION.md#coste-de-swiotlb-en-linux-directo) reducir SWIOTLB de 64 a 16 MiB aportó 49 728 KiB a Linux. En [otros 27 arranques virtuales](HARDWARE_VALIDATION.md#saturación-y-fragmentación-de-swiotlb-en-qemu), el límite de mapeos simultáneos de 128 KiB bajó de 512 a 128 y una solicitud de 256 KiB falló con el 50 % libre por fragmentación. Faltan pruebas con tráfico real. El perfil del OPPO conserva el búfer de 64 MiB y todas las exclusiones.

**Control en PC, 24 de diciembre de 2026.** La [repetición de EDGE y SLOT con EDK2 nativo](HARDWARE_VALIDATION.md#repetición-de-edge-y-slot-con-edk2-en-qemu) reprodujo las 24 filas de Linux y el incremento físico de 36 792 KiB. En la máquina virtual se conciliaron los 6 GiB por intervalo entre HOB, GCD, MMU y cinco mapas EFI. TYPES atribuyó en QEMU los 2 124 KiB altos a runtime y ACPI. El [seguimiento de las reservas de Linux por página](HARDWARE_VALIDATION.md#contabilidad-de-linux-por-página-en-qemu) atribuye los 72 KiB de coste adicional a 18 tablas de páginas en la simulación. Falta contrastar el desglose en la placa. La [auditoría entre DXE y Linux](HARDWARE_VALIDATION.md#auditoría-de-slot-entre-dxe-y-linux) ya reproduce en QEMU las cinco comprobaciones del mapa y los 4 024 252 KiB útiles. En el teléfono sigue vigente la medición de SLOT. El [observador de datos en QEMU](HARDWARE_VALIDATION.md#accesos-de-datos-observados-en-qemu) verificó las dos pasadas completas y la relectura de los cinco intervalos retenidos. Los 128 controles con etiquetas incompatibles se reiniciaron antes del barrido.

**Avance físico del 24 de diciembre de 2026.** [Los dos límites del segundo banco](HARDWARE_VALIDATION.md#dos-límites-medidos-en-el-cph2205) aportaron 16 148 KiB a EFI y 16 120 KiB a Linux. El OPPO midió **3 987 460 KiB** en `MemTotal`. Faltan 1 758 636 KiB para la referencia, con 1 562 136 KiB entre Android y EFI y 196 500 KiB entre EFI y Linux.

**Avance físico del 15 de diciembre de 2026.** [Linux ARM64 alcanzó 3 971 340 KiB](HARDWARE_VALIDATION.md#segundo-banco-medido-en-el-cph2205) en el CPH2205, el **69,1 %** de la referencia. El mapa EFI aportó 1 449 920 KiB por debajo de 4 GiB y 2 717 892 KiB desde esa dirección. Los **1 774 756 KiB** pendientes se reparten en 1 578 284 KiB entre la referencia y el mapa EFI y 196 472 KiB entre EFI y Linux.

**Franja alta.** El [perfil V2](HARDWARE_VALIDATION.md#reserva-alta-durante-la-carga-de-linux) evitó el conflicto con la página de ACPI. Linux ganó 96 064 KiB frente a los 3 617 740 KiB del [control de 31 franjas](HARDWARE_VALIDATION.md#entrega-de-las-31-franjas-a-linux). El ensayo del segundo banco identificó los 8 KiB restantes como un descriptor `EfiACPIReclaimMemory`, tipo 9, con atributos `0x9`. El descriptor no identifica el contenido de esas páginas.

**Primer intento de entrega de los 96 MiB.** Pasaron el inventario de consumidores y el [barrido de los 406 MiB](HARDWARE_VALIDATION.md#barrido-alto-en-el-cph2205). En ese intento ACPI usó la última página del intervalo alto después de liberarlo, lo que impidió iniciar Linux.

**RAM alta, 15 de diciembre de 2026.** Tras [cuatro arranques virtuales](HARDWARE_VALIDATION.md#traza-de-la-reserva-en-linux-419191), la [traza del CPH2205](HARDWARE_VALIDATION.md#reservas-del-kernel-de-recovery-en-el-cph2205) identificó al solicitante de los 96 MiB y confirmó la ubicación de las seis solicitudes dinámicas del recovery. SSMR conserva sus 400 MiB. El control de 31 franjas sigue disponible.

Las 31 franjas del primer banco suman 310 MiB. Linux confirmó el 12 de diciembre que los 317 440 KiB carecían de descriptor EFI. En el [perfil de control](HARDWARE_VALIDATION.md#mapa-efi-y-memtotal-en-el-mismo-arranque) se midieron 3 489 924 KiB de RAM general en EFI y 3 307 056 KiB en Linux.

El primer [barrido aislado](HARDWARE_VALIDATION.md#barrido-aislado-de-las-31-franjas) verificó 313 064 KiB y dejó aparte 4 376 KiB ocupados. Una segunda prueba verificó y liberó los 317 440 KiB completos. En ese mismo arranque Linux recibió los 31 intervalos por EFI y ganó **310 684 KiB en `MemTotal`**.

**Pruebas en PC y QEMU.** El plan admite las 38 extensiones de control y otras 63 candidatas. Se revisaron el tamaño de la tabla y el consumo de pila de SEC en tres compilaciones. Dos barridos virtuales conservaron las 31 páginas de separación. Se midió el cambio de `MemTotal` con el mismo kernel y las mismas reservas altas. [Comparación de los perfiles](HARDWARE_VALIDATION.md#simulación-de-28-y-63-intervalos-en-ram-baja)

**Inventario físico de SSPM del 14 de diciembre de 2026.** El CPH2205 confirmó el perfil de recovery, las etiquetas del módem, la reserva fija de SSPM y los 512 MiB libres según LK entre `0x80000000` y `0xa0000000`. Se reprodujeron los dos cálculos de PC. El inventario sólo leyó las tablas. Sigue abierta la cuestión del uso autónomo de esas páginas por SSPM. [Inventario y límites](HARDWARE_VALIDATION.md#inventario-de-sspm-y-perfil-de-recovery)

El [diagnóstico de las 31 franjas con controles adicionales](HARDWARE_VALIDATION.md#cuenta-de-ram-en-el-cph2205) reprodujo en la placa los totales anteriores de EFI y Linux. Se midieron 1 024 KiB en `SSPM FIXED` y 0 KiB en `SSPM BAND`, `PREFIX` y `SPLIT`. La cuenta del arranque cerró con un residuo de cero KiB. Aún se necesita evidencia del uso de la RAM por los coprocesadores.

**Siguiente paso de RAM.** [El análisis de los ocho intervalos bajos](HARDWARE_VALIDATION.md#solicitudes-que-alcanzan-los-ocho-intervalos-bajos) identifica 4 608 KiB que solo podría alcanzar la solicitud de SSPM. De [104 ubicaciones posibles](HARDWARE_VALIDATION.md#alcance-de-los-bloques-de-sspm), 88 se solaparían con un búfer temporal de LK. Determinar cómo comprobar el uso de memoria del coprocesador antes del [inicio de su servicio](HARDWARE_VALIDATION.md#inicio-del-servicio-de-sspm). Mantener las reservas de SSPM y excluir los 30 tramos de conectividad mientras falte aislamiento en el [control de CONN](HARDWARE_VALIDATION.md#aislamiento-medido-en-el-cph2205).

**Condición para igualar Android.** El [desglose de los 6 GiB tras el ensayo del segundo banco](HARDWARE_VALIDATION.md#límite-con-ssmr-reservado) fija un máximo teórico de 5 706 996 KiB con las reservas actuales. Además de validar más intervalos, estudiar cómo el SO de fábrica incorpora la CMA de SSMR a `MemTotal` y en qué condiciones solicita y devuelve páginas. Mantener la reserva EFI hasta demostrar la coordinación en la placa.

El [perfil de video](HARDWARE_VALIDATION.md#uso-previsto-de-los-400-mib-de-ssmr) configura 256 MiB para SVP y 80 MiB para WFD. En [dos configuraciones de QEMU](HARDWARE_VALIDATION.md#ciclos-de-asignación-de-cma-en-qemu), el consumidor sintético recuperó la totalidad de la reserva tras la devolución normal y tras una interrupción simulada. Falta acreditar el ciclo con el propietario real. El perfil del OPPO sigue protegiendo los 400 MiB.

**Otros intervalos bajos.** El [inventario de conectividad y coprocesadores](HARDWARE_VALIDATION.md#inventario-de-conectividad-y-coprocesadores) comprobó los enlaces de Wi-Fi y consys y las solicitudes de ADSP y SCP en una captura de recovery. El barrido del 15 de diciembre volvió a contrastar el inventario en el CPH2205. Falta establecer qué dispositivos pueden acceder por su cuenta a esas páginas. La [ampliación de 30 franjas simulada en PC](HARDWARE_VALIDATION.md#ampliación-de-30-franjas-en-qemu) sigue fuera del mapa que se entrega al sistema en la placa.

La entrega al SO requiere además comprobar el destino de la CMA de SSMR. En QEMU, habilitar las franjas aumentó `MemTotal` en 316 840 KiB con la misma CMA alta. En otro ensayo, con los 400 MiB altos reservados por EFI, el controlador virtual recibió un área que se solapó con 250 MiB de los candidatos cuando se le ofreció una alternativa baja. Hay que verificar la política del SO que reciba las páginas, comprobar la ubicación de la reserva si se activa el controlador y medir el total utilizable en ese mismo arranque. [Tramos candidatos](HARDWARE_VALIDATION.md#310-mib-del-primer-banco-condicionados-por-ssmr) · [Comparación entre reserva y asignación](HARDWARE_VALIDATION.md#reserva-efi-y-ubicación-de-la-cma-en-el-mismo-arranque-virtual)

En la prueba de Linux con ACPI, los 400 MiB de la ventana histórica de SSMR permanecieron reservados en EFI y el alcance calculado sobre las 31 franjas fue de 0 KiB. La validación se limita al kernel y al initramfs probados. Sigue pendiente la coordinación para sistemas que activen el controlador SSMR. [Medición física y cálculo de alcance](HARDWARE_VALIDATION.md#alcance-de-una-cma-contigua-según-el-mapa-efi)

SEC verificó en el OPPO dos rangos que suman 6 GiB. DXE asignó simultáneamente una página baja y otra alta, verificó los patrones con mantenimiento de caché y liberó ambas. El 11 de diciembre un segundo diagnóstico verificó 3,246 GiB en el teléfono y cuantificó la memoria convencional del mapa ampliado. De los 18 intervalos candidatos pendientes (1,771 GiB en la captura histórica), el análisis de las seis reservas dinámicas delimitó cinco tramos nuevos por un total de 10 248 KiB. El diagnóstico pasó en dos configuraciones de QEMU. En el OPPO verificó otros 5 880 KiB bajos, para un total físico de **3 409 340 KiB**. El comparador reconstruyó una única distribución de las seis solicitudes que reproduce la captura de Linux. Tras excluir también la distribución alternativa, SEC confirmó en el OPPO **5,019 GiB candidatos**. La foto muestra los mismos contadores bajos y altos que el modelo. Queda por validar en DXE qué páginas adicionales se pueden asignar, escribir, releer y liberar. [Contadores de los barridos](HARDWARE_VALIDATION.md#cinco-intervalos-fuera-de-las-reservas-dinámicas) · [Reconstrucción de las reservas](HARDWARE_VALIDATION.md#ubicación-de-las-seis-solicitudes-de-linux)

La fase se cierra al registrar resultados físicos por componente y una regresión conjunta. Los ensayos con imágenes virtuales sirven para depurar la implementación. Una capacidad pendiente por falta de documentación, acceso o periféricos queda abierta, con la medición o intervención que falta. El estado de la última sesión incluye el resultado físico del primer secundario. [Validación de hardware](HARDWARE_VALIDATION.md)

## Fase 2. Optimización de MSDC1

**Meta medida en la tarjeta de pruebas.** Usar como referencia [ColorOS F.72 en el CPH2205](MICROSD.md#referencia-de-coloros-f72). Con una petición en curso, igualar o superar 19 515 KiB/s en los primeros 16 MiB con bloques de 64 KiB y 21 882 KiB/s en 256 MiB con bloques de 1 MiB. Para lecturas aleatorias de 4 KiB, buscar p50 ≤ 0,673 ms y p95 ≤ 0,769 ms. Comparar cinco pasadas con las mismas posiciones y huellas, excluyendo el coste de la huella del tiempo de cada petición. Conservar también el tiempo total, p99 y el máximo. Una mejora requiere integridad y estabilidad en la placa.

**Primer avance físico.** [STREAM a 13 MHz](MICROSD.md#stream-en-el-oppo-a-13-mhz) completó la lectura multibloque con parada explícita en el OPPO. Dio 6 018 KiB/s secuenciales y 2 694 KiB/s aleatorios, con p50 de 1,521 ms y p95 de 1,881 ms en 4 KiB. Esta medición precede a la prueba de cambio de reloj. El perfil de 13 MHz sigue como referencia de regresión.

**Segundo avance físico.** [RATE a 22,75 MHz](MICROSD.md#rate-en-el-oppo-a-2275-mhz) subió a 10 356 KiB/s secuenciales y 3 335 KiB/s aleatorios. En 4 KiB, p50 quedó en 1,238 ms y p95 en 1,601 ms. La tarjeta anunció High Speed.

**Tercer avance físico.** [PACE a 48 MHz](MICROSD.md#pace-en-el-oppo-a-48-mhz) confirmó High Speed y la búsqueda indexada en FAT32. Dio 16 010 KiB/s secuenciales y 5 148 KiB/s aleatorios, con p50 de 0,789 ms y p95 de 0,876 ms en 4 KiB. Ese resultado proporciona un control para BURST.

**Cuarto avance físico.** [BURST](MICROSD.md#burst-en-el-oppo-a-48-mhz) superó el objetivo aleatorio de 4 KiB. Las cinco pasadas dieron una mediana de 6 541 KiB/s, p50 de 0,622 ms y p95 de 0,731 ms. El prefijo alcanzó el 95,6 % de la referencia y el tramo sostenido el 90,5 %. Queda reducir el tiempo de transferencia secuencial manteniendo la latencia aleatoria y las cuatro huellas. El aviso heredado tapó dos filas en parte y el inicio de una tasa individual.

**Quinto avance físico.** [BURST v2](MICROSD.md#burst-v2-en-el-oppo-a-48-mhz) dejó las veinte tasas legibles. Las cinco pasadas aleatorias superaron la velocidad de referencia, con p50 de 0,621 ms y p95 de 0,731 ms. Se alcanzó el 96,2 % en el prefijo y el 91,2 % en la lectura sostenida. El tiempo de entrega de datos aún excede el presupuesto por MiB de ColorOS.

**Sexto avance físico.** [BURST con DMA](MICROSD.md#burst-con-recepción-dma-a-48-mhz) completó las veinte pasadas y las 4 481 recepciones con las guardas intactas. La mediana sostenida alcanzó 21,347 de los 21,369 MiB/s de ColorOS. La lectura aleatoria de 4 KiB mantuvo PIO con una mediana de 0,621 ms. La puesta a punto de MSDC1 queda en pausa.

**Punto de partida.** MSDC1 en `0x11240000`, fuente de 26 MHz, inicialización a unos 382 kHz y lectura inicial a 6,5 MHz. El perfil de cuatro bits a 13 MHz usa PIO y un CMD17 por sector de 512 bytes. En el OPPO se leyeron 16 MiB a **1141 KiB/s**. La tarjeta probada anunció 25 MHz en el CSD. Los selectores VMC/VMCH corresponden a 3,0 V. La recepción DMA se validó en el diagnóstico de 48 MHz. UHS-I y tuning quedan pendientes. [Evidencia y referencias del lector](MICROSD.md)

1. **Transferencias.** Atender peticiones multibloque de Block I/O con CMD18 y terminación CMD12 cuando corresponda. Medir FIFO, tiempos de espera y coste de PIO. Incorporar DMA tras verificar capacidades, alineación, direccionamiento del dispositivo, límites de buffers, mantenimiento de cachés y recuperación en transferencias parciales.
2. **Modos de la tarjeta y la placa.** Contrastar fuentes de reloj, selectores, divisores, pads, temporizaciones y alimentación con las fuentes fijadas de OPPO. Investigar Default Speed hasta 25 MHz, High Speed hasta 50 MHz y UHS-I SDR12, SDR25, SDR50, DDR50 y SDR104. Seleccionar ancho con ACMD6 y función con CMD6. Exigir evidencia física y eléctrica de la placa y de la tarjeta antes de CMD11 a 1,8 V. Usar CMD19 para tuning en los modos aplicables.
3. **Selección y recuperación.** Inicializar a baja frecuencia. Elegir el modo más rápido validado a la vez para MSDC1, MT6779, placa, tarjeta y controlador. Seleccionar automáticamente High Speed a 50 MHz cuando esté validado y preferir un modo UHS-I superior si demuestra mayor rendimiento estable. Mantener el modo y el reloj durante las lecturas. Ante CRC, timeout, tuning fallido o discrepancia de datos, terminar o recuperar la transferencia y descender a un perfil validado. Conservar cuatro bits a 13 MHz como alternativa conocida.
4. **Medición.** Usar tarjetas dedicadas cuando estén disponibles, inicialmente en lectura. Comparar con Android en la misma tarjeta y archivos de 16, 64, 256, 512 y 1024 MiB cuando sea viable. Registrar modo, reloj real, ancho, PIO/DMA, tamaño de petición, patrón secuencial o aleatorio, latencia, caché, CRC, timeouts, repeticiones y SHA-256. Conservar resultados fallidos. Objetivos sucesivos de 5–10 MB/s y 10–20 MB/s, y después el máximo estable dentro de especificación, incluso por encima de 20 o 40 MB/s si las mediciones lo permiten. Informar MB/s decimales o KiB/s con su unidad.

## Método de trabajo y recuperación

Desarrollar primero en QEMU ARM64 con ocho vCPU, 6 GiB, memoria alta, modelos MMIO, discos desechables y USB virtual. Probar errores, recuperación y regresiones con pruebas unitarias y de integración, ASan, UBSan y análisis estático. Compilar para ARM64 e inspeccionar las imágenes. Registrar por separado inspección, compilación, simulación y ejecución en el OPPO.

Agrupar pruebas físicas compatibles. Cuando haga falta el teléfono, preguntar al propietario indicando componente, validación virtual, motivo, operación, riesgo y preparación. Comprobar batería mínima del 20 %, respaldos y regreso a Android. Mantener microSD y UFS inicialmente en lectura. Los cambios destructivos requieren autorización explícita. El código, identificadores y comentarios se mantienen en inglés. La entrada y los controladores de placa son propios, con EDK2 como base, sin BootShim ni Linux en el arranque. Documentar la procedencia y licencias de las referencias y publicar solo resultados revisados.

## WinPE y Windows ARM64

El [46](WINDOWS11.md#resultado-en-el-cph2205) llegó a `INACCESSIBLE BOOT DEVICE` en el CPH2205 y en QEMU. El [47](WINDOWS11-PORT.md#resultado-en-el-cph2205) presentó el volumen al kernel con un miniport propio. El propietario vio «Un momento…» en el teléfono y comunicó la misma pantalla más de dos horas después. En el modelo, una prueba llegó a la lista de países. Se restauró el recovery de F.72 y se comprobaron los 105 archivos de la tarjeta.

El [48](WINDOWS11-TOUCH.md#resultado-en-el-cph2205) permitió
desplazar la lista de países en dos arranques de la VM. En el OPPO
apareció `CRITICAL_PROCESS_DIED` tras «Un momento…». No se pudo comprobar
el táctil. Se restauró el recovery original y se verificó ColorOS F.72.

Para cerrar esta fase siguen pendientes la entrada física, un volumen persistente y un arranque repetible hasta el escritorio. Tras `ExitBootServices()`, Windows requiere sus propios controladores de almacenamiento, USB, entrada y otros dispositivos, además de ACPI y los servicios runtime aplicables. La aceleración PowerVR y la integración con el menú Fastbootd conservan sus antecedentes. Antes de trabajar en ese menú se avisará al propietario.

El [45](MICROSD.md#winpe-arm64-con-mezcla-constante-45) mantuvo el WIM del 44.
Al [activar la mezcla constante](DISPLAY_HANDOFF.md#mezcla-constante-del-plano-de-winpe-45)
se vieron en el OPPO la fila azul de la consola y el panel completo. Windows
contó 4 220 592 KiB, exactamente lo anunciado por UEFI. `ver` se ejecutó
automáticamente. El programa mostró `WPEINIT=0`, `CELDAS OK`, `CPU 1`,
`TECLADOS 0`, `RAW 0` y solo `X:`. Queda contrastar el [recuento de CPU](ACPI.md#procesadores-observados-en-winpe-45)
con las ocho entradas GICC de la MADT y la prueba de arranque secundario.

En la placa virtual genérica, la misma imagen de WinPE permitió escribir
`ver` mediante un teclado USB y leer un volumen USB de prueba. En el OPPO
queda comprobar el rol host, la alimentación del periférico y el registro
de una tecla real. La siguiente prueba de almacenamiento debe leer un
archivo conocido desde Windows después de la salida de UEFI.

Para el escritorio completo quedan tres pruebas que el panel por sí solo
no cubre.

1. Registrar entrada real y ejecutar un comando solicitado por el operador
   en dos arranques. Distinguir la respuesta a una tecla de la salida automática.
2. Identificar un volumen persistente después de `ExitBootServices` y
   contrastar una lectura conocida desde Windows. Mantener el medio de
   prueba protegido. Verificar el controlador de inicio en un volumen de
   pruebas separado antes de plantear una instalación.
3. Arrancar una sesión de Windows ARM64 con Explorer, entrada operativa y
   persistencia después de reiniciar. La aceleración gráfica se mide aparte.

## Historial de implementación

Las secciones siguientes conservan los resultados y tareas de la secuencia anterior. Las prioridades vigentes están en las fases anteriores.

## Recuperación de Android — completada; precauciones vigentes

- [x] Restaurar recovery original y comprobar sus 64 MiB mediante lectura.
- [x] Confirmar boot y recovery originales en una nueva sesión MediaTek.
- [x] Documentar las actualizaciones de claves hechas por el recovery durante
  el diagnóstico y suspender instalaciones que retengan el ramdisk OEM.
- [x] Verificar de nuevo Android tras el restablecimiento autorizado: arranque
  completo, bootloader desbloqueado y batería cargando por encima del mínimo.
- [x] Revisar servicios, montajes y propiedades AVB. El nuevo PID 1 no retiene
  servicios OEM ni monta sistemas de archivos persistentes.
- [x] Ejecutar el inventario mínimo, recibirlo por USB, volver a Android y
  restaurar de nuevo el recovery original; batería final 46 %.

## 1. Inventario y preparación — en curso

- [x] Registrar modelo, SoC, proyecto y firmware de referencia.
- [x] Extraer del respaldo la configuración real del kernel del recovery.
- [x] Confirmar que el recovery stock no tiene `CONFIG_KEXEC` habilitado.
- [x] Separar el repositorio público de los respaldos privados.
- [x] Fijar 20 % como batería mínima y comprobar sus límites en PC.
- [x] Extraer del DTB base CPU, GIC, UART, watchdog y reservas estáticas.
- [x] Compilar una biblioteca inicial de plataforma para ARM64 y comprobar
  propuestas de región de carga en PC.
- [x] Capturar el device tree activo, reservas declaradas, iomem y datos de
  pantalla mediante el diagnóstico Linux propio.
- [ ] Completar la interpretación de reservas dinámicas y el mapa propio de
  UEFI; validar estado de entrada y mecanismos de reinicio antes de Linux.
- [ ] Fijar revisiones y revisar las licencias de los componentes que se reutilicen.

## 2. Primera ejecución nativa — SEC, MMU y núcleo DXE observados

- [x] Escribir una entrada ARM64 propia y comprobar argumentos, pila y vectores
  mediante pruebas de sistema QEMU en EL1 y EL2.
- [x] Escribir operaciones BLT propias, comprobar límites con ASan/UBSan y
  construir las tres bibliotecas con EDK2 para AArch64.
- [x] Escribir el lector FDT propio en C, contrastarlo con la captura privada y
  compilar la cuarta biblioteca con EDK2 para AArch64.
- [x] Interpretar RAM, reservas, initrd, tags y PSCI con C propio y contrastar
  la quinta biblioteca contra esa captura sin operar el teléfono.
- [x] Definir y comprobar la política inicial: reservas fijas protegidas,
  dinámicas diferidas al OS y nodo vacío comprobado sin propiedades.
- [x] Contrastar en PC una propuesta de pool inicial e imagen con la captura,
  sin asignar memoria física ni considerarla un mapa completo de RAM.
- [x] Implementar HOBs y mapa MMU acotado en el prototipo SEC; código compilado,
  con validación física acotada mediante la variante corta MMU.
- [x] Componer el primer FD con entrada directa a SEC, núcleo DXE y Shell;
  comprobar cabeceras, módulos y entrada en PC.
- [x] Construir una variante corta de SEC separada de DXE y Shell y detectar,
  mediante expdb, el rechazo de su primer contenedor por falta de gzip.
- [x] Corregir y comprobar en PC el transporte gzip acotado, conservando el FD
  y la entrada propios. Restaurar y verificar el recovery tras el primer intento.
- [x] Observar la franja verde de SEC con gzip y confirmar el regreso automático
  a Android con arranque completo y motivo `reboot`; no se midió el reset PSCI.
- [x] Observar las tres franjas de la variante MMU, que comprueba HOBs, cambio
  de pila y bits M/C/I de SCTLR, y confirmar arranque completo de Android.
- [x] Contrastar el orden nativo rojo=16/azul=0 mediante las fotos de los dos
  candidatos: el azul dejó de verse rojo.
- [ ] Medir y validar en el OPPO esa materialización y una vía de restauración
  independiente de los temporizadores del prototipo.
- [x] Comprobar el reinicio manual con botones desde los diagnósticos detenidos,
  volver a Android y restaurar recovery original. Ese resultado no garantiza
  recuperación frente a cualquier fallo de hardware.
- [x] Observar el núcleo DXE mediante el registro de texto propio y localizar
  sus protocolos ausentes en fotografías revisadas.
- Revisar el protocolo de entrada de LK, estado ARM64, memoria y reservas.
- Evaluar la disponibilidad real de un arranque de prueba temporal.
- Validar la entrada ARM64 propia, sin BootShim, conservando el FDT que entrega
  LK y con diagnóstico observable.
- Validar cachés, MMU, temporizador, interrupciones y watchdog en el teléfono.

Las dos primeras pruebas de transferencia de imágenes originales mediante
`fastboot boot` no demostraron ejecución desde RAM. Tras la prueba de recovery
se observó `lk_crash` y retorno automático a Android. Se debe investigar el
manejo del comando en LK o preparar una vía alternativa de diagnóstico.

El éxito de esta etapa requiere evidencia física. Una compilación correcta por
sí sola no demuestra que el payload se haya ejecutado.

## 3. UEFI Shell — arranque visible; entrada pendiente

- [x] Integrar núcleo EDK2 y Shell en un prototipo de compilación, con GOP y BDS
  propios y variables solo en RAM.
- [x] Probar el controlador GOP real con servicios simulados y ASan/UBSan.
- [x] Observar texto de consola UEFI en el OPPO, mediante el mensaje de excepción.
- [ ] Implementar y verificar un mecanismo de entrada en el OPPO.
- [x] Verificar ejecución del núcleo DXE y de su diagnóstico sobre la plataforma física.
- [x] Observar el encabezado UEFI Interactive Shell v2.2 y el prompt Shell> en el OPPO.
- [ ] Ejecutar y comprobar comandos mediante la entrada física.
- [x] Probar el primer candidato integrado y registrar el bloqueo en las tres
  franjas de SEC; no se observó BDS/Shell ni reset automático en 142 segundos.
- [x] Añadir diagnóstico propio para localizar el bloqueo de carga o ejecución de DXE.
- [x] Corregir el bootstrap PCD y observar físicamente la carga de controladores,
  dejando Capsule como único protocolo arquitectónico ausente.
- [x] Compilar servicios Capsule propios que declaran operaciones no compatibles,
  comprobar el controlador con sanitizadores y verificar su PE generado.
- [x] Superar la comprobación arquitectónica del núcleo y llegar desde BDS a la
  carga y entrada de Shell.efi; el retorno Unsupported impidió inicializarla.
- [x] Verificar consola UEFI visible e inicialización de la Shell hasta el prompt.
- [x] Corregir el requisito HII y verificar sus valores efectivos en el build.
- [x] Probar en PC el temporizador temprano del BDS, la consulta del contador al
  regresar una aplicación y el ciclo de vida de su handle bajo sanitizadores.
- [x] Observar retorno automático a Android tras el rechazo de Shell con HII
  habilitado; restaurar recovery original y comprobar arranque completo.
- [x] Probar en PC la selección y activación explícita del modo de consola.
- [x] Observar instalaciones de ShellParameters/Shell y localizar la excepción
  posterior mediante el binario exacto y la fotografía del sexto intento.
- [ ] Verificar el plazo y retorno de BDS en el teléfono, sin depender de ellos
  como única vía de recuperación.
- Validar arranque repetible y salida mediante reinicio controlado.

El código específico se escribe aquí o se reutiliza de repositorios del
propietario tras comprobar autoría. Véase [ORIGIN.md](ORIGIN.md).

La primera prueba puede limitarse a RAM y consola. UFS, microSD y USB tendrán
validación independiente; su funcionamiento no se presumirá por compartir SoC.

### microSD y cargador ARM64 — en curso

- [x] Inspeccionar desde Android una tarjeta vfat con aplicación EFI ARM64.
- [x] Implementar lector MSDC1 propio mediante PIO y enlace Block I/O de solo lectura.
- [x] Probar capacidad, direccionamiento, fallos y aislamiento con modelos de PC.
- [x] Compilar variante ARM64 con particiones y FAT de la dependencia EDK2.
- [x] Verificar enumeración y lectura de la tarjeta desde el firmware físico.
- [x] Abrir y cargar BOOTAA64.EFI desde esa tarjeta en el OPPO.
- [x] Observar Windows Boot Manager y documentar el punto alcanzado.
- [x] Verificar lectura de cuatro bits a 13 MHz y comparar un prefijo de 16 MiB con Android.
- [x] Confirmar RAM adicional visible en el mapa UEFI: 2100 MiB libres antes del cargador.
- [x] Probar la variante con ACPI y registrar la pantalla de bugcheck Windows
  `SYSTEM_PTE_MISUSE`, retorno automático y restauración del recovery (32).
- [x] Capturar `IO1_INITIALIZATION_FAILED` con la copia diagnóstica del WIM (33);
  el icono de carga fue informado por el propietario sin foto, y WinPE no completó
  el arranque. El cambio de código no demuestra la corrección del fallo anterior.
- [x] Inspeccionar los 54 controladores de arranque y comparar el WIM original
  y diagnóstico en PC (34), sin declarar la simulación como validación del OPPO.
- [x] Validar una referencia oficial ARM64 independiente en PC: ejecuta `ver`
  en una VM EL1 con SMC. En la prueba física 35 muestra logo y
  `IRQL_NOT_LESS_OR_EQUAL`, indicando `ntoskrnl.exe`; causa aún sin aislar.
- [x] Retirar la capa Orange State heredada al entrar en EDK2 sin cambiar
  el estado de desbloqueo. [Confirmado en el OPPO con BURST v2](DISPLAY_HANDOFF.md#comprobación-en-el-cph2205).
  El selector pasó de `0x12` a `0x10` y el informe volvió a ser legible.
  La presentación en WinPE se comprobó por separado en el 45.
- [x] Probar una copia diagnóstica de la referencia oficial (38): `ver` y
  CrashControl comprobados en VM; en el OPPO repite `SYSTEM_PTE_MISUSE` con
  filas numéricas parcialmente ocultas. No hay cuatro parámetros completos.
  Recovery original restaurado al cierre de esa prueba.
- [x] Separar en el plan de memoria los mapeos de SEC del tipo UEFI de las
  reservas estáticas para el perfil ACPI (39). Verificado con la captura de
  FDT, pruebas de PC y compilación ARM64.
- [x] Alcanzar una ventana de consola de WinPE desde la microSD física (39).
  ADB confirmó el retorno a Android. El propietario informó que la consola
  seguía vacía y que el hub USB parecía estar sin alimentación.
- [x] Comprobar en VM la versión automática y el retorno de `wpeinit` con
  marcas en `Startnet.cmd` (40).
- [x] Confirmar la ejecución del comando `title` de `Startnet.cmd` en el OPPO
  (40). Apareció el título específico del diagnóstico y la consola quedó vacía.
- [x] Mostrar la versión de WinPE y el retorno de `wpeinit` en el título
  de consola en una VM ARM64 (41).
- [x] Confirmar `ver` en WinPE desde microSD física (41). El título mostró
  la versión `10.0.26100.1` en la etapa 3.
- [x] Confirmar el retorno de `wpeinit` en el OPPO (42). El título mostró
  `WPEINIT=0` con la versión `10.0.26100.1`.
- [x] Recuperar la visibilidad de consola y panel, contrastar la RAM física
  con el mapa de UEFI y verificar `CELDAS OK` en el OPPO (45).
- [ ] Validar un entorno WinPE utilizable desde microSD, con entrada básica
  y un comando comprobado.
- [ ] Repetir y documentar el arranque correcto de WinPE desde la tarjeta.
- [x] Llegar en frío a la configuración inicial de Windows 11 Pro ARM64
  en el modelo del CPH2205, con la microSD virtual como único medio (47).
- [x] Superar la parada del 46 y mostrar «Un momento…» en el OPPO (47).
- [x] Llegar al selector de país en dos arranques de la VM y desplazar la
  lista en ambos sentidos con el FT3518 simulado (48).
- [ ] Investigar el 0xEF del 48 con datos de la ejecución que falla.
- [ ] Comprobar la detección del FT3518 y el desplazamiento en el selector
  de país en el OPPO.
- [ ] Leer un archivo conocido en la microSD física desde Windows tras salir de UEFI.
- [ ] Validar Windows 11 ARM64 desde microSD hasta el escritorio con entrada
  básica y comprobar un nuevo arranque.

Véase [MICROSD.md](MICROSD.md). No se ha iniciado la integración de Fastbootd.

### ACPI — generación en PC y perfil GICv3 observado

- [x] Construir RSDP/XSDT/FADT/DSDT/MADT/GTDT con código propio y validar bytes,
  checksums y AML en PC, sin instalar tablas.
- [x] Validar el perfil del FDT antes de leer registros GICv3.
- [x] Observar físicamente las ocho asociaciones entre afinidad y redistributor,
  volver a Android y restaurar el recovery original en el intento 28.
- [x] Vincular el perfil obtenido en cada arranque al generador y comprobar la
  reserva/publicación con servicios UEFI simulados y compilación ARM64 (29).
- [x] Verificar físicamente reserva, publicación y lectura posterior de las tablas
  y restaurar el recovery original (30).
- [x] Observar EL1, SRE y PSCI 1.0, soporte anunciado de CPU_ON64 y estado de
  las ocho afinidades sin arrancar CPU; retorno automático y restauración (31).
- [ ] Validar ejecución secundaria, entrega de interrupciones y los demás
  requisitos de plataforma para el OS.

Véase [ACPI.md](ACPI.md). El error `0xc0000225` no tiene aún una causa demostrada.

## 4. Opción en Fastbootd — pendiente

- Avisar al propietario antes de iniciar esta fase: quiere cambiar a Astra.
- Estudiar cómo el recovery OPPO construye el menú y despacha sus acciones.
- Evaluar adaptación del recovery o una interfaz personalizada con Fastbootd.
- Implementar un mecanismo real de transferencia a EDK2. Kexec requeriría un
  kernel compatible, un cargador adecuado y validación del estado de hardware.
- Conectar la opción **UEFI Shell** únicamente cuando exista un payload probado.

El protocolo Fastbootd y la interfaz gráfica del recovery son componentes
distintos. Añadir una etiqueta al menú no proporciona por sí mismo el arranque.

## 5. Logo original y arranque de Windows — preparación en PC

- [x] Extraer de un firmware propio la marca OPPO y convertirla a BMP.
- [x] Construir y comprobar metadatos BGRT en PC y compilar la biblioteca ARM64.
- [ ] Dibujar el logo mediante GOP, reservar su BMP e instalar BGRT.
- [ ] Validar visibilidad y transición al cargador de Windows en el teléfono.

Esta etapa no implica que Windows ya pueda arrancar. Véase
[LOGO_BGRT.md](LOGO_BGRT.md).

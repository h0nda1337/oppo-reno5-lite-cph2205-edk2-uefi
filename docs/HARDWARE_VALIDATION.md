# Validación de hardware del CPH2205

## Prueba física del 8 de diciembre de 2026

El diagnóstico EDK2 llegó a BDS. La pantalla mostró PSCI 1.0, SRE habilitado y resultado satisfactorio en la afinidad de arranque `0x0` (Cortex-A55). La llamada `CPU_ON64` para la afinidad `0x100` devolvió éxito según el flujo del binario. La espera posterior terminó con `TIME OUT`. Para terminar, esa espera requiere tanto la respuesta del secundario en la página compartida como la confirmación OFF mediante `AFFINITY_INFO64`. Esta versión registra un resultado conjunto. `MIDR=0` en esa fila es el valor de salida que imprime ante error. El punto exacto entre entrada, comunicación y apagado sigue abierto. Los seis secundarios restantes no se intentaron.

![Resultado físico del primer secundario, afinidad 0x100](images/native-cpu-start-timeout.jpg)

Se utilizó un diagnóstico aislado de 90 segundos con una página de trabajo propia. El ensayo empezó con 46 % de batería. Android volvió a estar disponible por ADB. Se comprobó la huella de la copia original, Fastboot confirmó la escritura de los 64 MiB de recovery y después ADB verificó el arranque completo de Android al 47 %. La microSD y las LU de Android quedaron fuera de la prueba.

El siguiente diagnóstico de CPU necesita distinguir la primera instrucción visible del secundario, el progreso del contador, la publicación de la respuesta y el estado final de afinidad. Debe conservar la página si el secundario aún pudiera utilizarla. Investigar el punto de coherencia del código y del buzón, dirección física de entrada y estado inicial de caché/MMU antes de probar otra afinidad. [Contrato y pruebas anteriores de PSCI y ACPI](ACPI.md)

## Qué se ha medido

| Componente | Entorno y resultado | Pendiente en el teléfono |
| --- | --- | --- |
| RAM | Inspección del handoff LK v2, FDT y `iomem` capturados. Dos rangos físicos, `[0x40000000, 0xc0000000)` de 2 GiB y `[0xc0000000, 0x1c0000000)` de 4 GiB. Android informa `MemTotal=5746096 kB`. | DXE verificó 3,246 GiB en las dos ventanas y midió las páginas ocupadas. Un segundo barrido añadió 5 880 KiB bajos y contabilizó 4 368 KiB ocupados en cinco tramos. SEC contrastó las seis solicitudes dinámicas y contó 5,019 GiB candidatos. En un mismo arranque físico desde microSD, Linux midió 3 489 924 KiB de RAM de propósito general en EFI y 3 307 056 KiB en `MemTotal`. |
| CPU | Android mostró ocho CPU en línea, seis con parte MIDR `0xd05` y dos con `0xd0a`. EDK2 identificó antes las ocho asociaciones GICR/afinidad. En esta prueba nativa el primer secundario agotó el plazo. | Confirmar el tramo exacto del timeout y, después, ejecución, respuesta, interrupciones y apagado individual de cada secundario. |
| UFS | En Android, el host `11270000.ufshci` usa `ufshcd-mtk` y la PHY `11fa0000.phy` usa `ufs_mtk_phy`. Se vieron las LU SCSI 0, 1 y 2, con discos sda, sdb y sdc. El usuario ADB no tuvo acceso al número de sectores de cada disco en sysfs ni a `/proc/partitions` para medir capacidad. | Identidad y capacidades por LU en UEFI, puesta en marcha MT6779, traducción DMA, enlace y lecturas repetibles con comparación de datos. |
| USB | Con el cable al PC, Android enlazó `11201000.usb0` a `mtu3`, indicó `current_mode=ufp` y `host_connected=false`. El propietario observó que el hub parecía no recibir alimentación. | Determinar rol y VBUS por medición con accesorios de referencia. Probar teclado, ratón, disco y ambos tipos de hub mediante el controlador nativo. |
| ACPI y runtime | En el OPPO se verificó antes la instalación y lectura de tablas. En QEMU se observaron un evento de temporizador, `ExitBootServices()` y `GetTime()` en modo físico con AAVMF. | Entrega de interrupciones y temporizadores por afinidad, transición completa y servicios runtime propios. Conservar los bugchecks históricos como evidencia sin atribuirles una causa. |

### Inventario de memoria en SEC

La sonda `NATIVE_LK_MEMORY_PROBE=1` lee las tablas LK v2 del FDT que recibe EDK2. Verifica longitudes, versión y conteos, exige que la unión de rangos físicos coincida con la RAM del FDT y comprueba la propiedad de cada bloque. Acepta bancos adyacentes con divisiones diferentes y detecta huecos, solapamientos y desbordamientos. Del espacio libre de LK por encima de 4 GiB descuenta las reservas fijas, TEE/LCA y las regiones en uso por SEC. Solo cuenta páginas completas. La sonda imprime el resultado y solicita el reinicio tras diez segundos.

Con el FDT capturado, el mismo código en el PC y en QEMU de espacio de usuario AArch64 contó `0xbffff000` bytes altos después de las exclusiones fijas. El cruce independiente con los recursos de Linux reduce esa cifra a `0xa0044000`. La diferencia importa al preparar el mapa de UEFI. Por ejemplo, el nodo SSMR solicita 400 MiB con alineación de 16 MiB y contiene una propiedad singular `alloc-range` de 256 MiB. El código genérico del kernel de referencia consulta la forma plural `alloc-ranges` y, si falta, solicita memoria sin esa restricción de dirección. La dirección requiere evidencia del asignador. [Asignador de reservas del kernel de OPPO](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/0e1e01b9fb281b02d1f50f12ea475d881f3fafd5/drivers/of/of_reserved_mem.c#L118-L159)

**Ejecución en el OPPO, 8 de diciembre de 2026.** SEC llegó a `LK END INVENTORY` en EL1. En pantalla se leen dos rangos, 6 GiB instalados, 14 bloques libres, 23 reservas de propietarios y seis solicitudes dinámicas. El intervalo alto tras las exclusiones fijas es `[0x100000000, 0x1bffff000)`, de `0xbffff000` bytes. Coincide con la medición sobre la captura. Esta primera sonda terminó en SEC con el pool inicial y cero regiones adicionales. La prueba posterior en DXE comprobó una página en cada lado del límite de 4 GiB.

El teléfono entró en la prueba con 48 % de batería. Después del retorno a Android se restauró la copia original de recovery, Fastboot confirmó la escritura y ADB verificó el arranque completo de Android con 49 %.

![Inventario de RAM mostrado por SEC en el OPPO](images/native-lk-ram-inventory.jpg)

En Android, una lectura posterior por ADB devolvió `CmaTotal: 409600 kB` (400 MiB). El directorio del nodo SSMR contenía `size`, `alignment` y `alloc-range`; la sesión carecía de acceso de lectura a sus valores, al mapa `/proc/iomem` y al registro del kernel. La configuración del kernel original de recovery incluye CMA y SSMR, con debugfs desactivado. El total de CMA corrobora el tamaño agregado.

Por separado, un registro histórico del controlador `memory-ssmr` del OPPO dio una base de `0x1a6000000` y un tamaño de `0x19000000`. El comparador verificó la alineación de 16 MiB, el tamaño del FDT y la cobertura íntegra de `[0x1a6000000, 0x1bf000000)` por RAM marcada como reservada en el `iomem` capturado. En la fuente de OPPO, el controlador obtiene ese par de la región asociada por `memory-region`. Este dato identifica la asignación de aquel arranque de Linux. La publicación de RAM en EDK2 requiere una política que proteja las reservas dinámicas al construir los HOB del arranque presente. El archivo de registro completo se conserva en privado. [Controlador SSMR del kernel de OPPO](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/0e1e01b9fb281b02d1f50f12ea475d881f3fafd5/drivers/misc/mediatek/trusted_mem/ssmr/memory_ssmr.c#L384-L410)

Para reproducir los casos sintéticos con ASan, UBSan y QEMU AArch64, ejecutar `EDK2_HEADERS=third_party/edk2 bash scripts/test_lk_inventory.sh`. Un argumento opcional permite contrastar localmente el FDT capturado. La sonda SEC y sus pruebas dejan la asignación de memoria alta para un ensayo posterior.

### Ventanas para el diagnóstico de páginas

La política de laboratorio toma dos ventanas que el mapa histórico de Linux identificó como RAM utilizable. En cada ejecución vuelve a intersectarlas con los bloques libres del LK y descuenta las reservas fijas, TEE, LCA, imagen, FDT, initrd y pool inicial. Requiere los dos rangos de DRAM del CPH2205, las cinco solicitudes dinámicas bajas con sus tamaños, alineaciones y ventanas, y el vínculo mediante `memory-region` entre el controlador SSMR y la región CMA. Conserva fuera del plan todas las ventanas bajas solicitadas, la ventana singular de SSMR y la zona reservada alta. Si los 400 MiB previstos para SSMR dejan de estar íntegramente libres en el inventario de LK después de descontar las exclusiones fijas, rechaza el plan.

| Ventana candidata (fin exclusivo) | Bytes con el FDT capturado |
| --- | ---: |
| `[0xd0000000, 0xffff6000)` | 805 265 408 |
| `[0x100000000, 0x1a0000000)` | 2 684 354 560 |

En el PC con sanitizadores y en QEMU de espacio de usuario AArch64 se obtuvieron los mismos dos intervalos. Una reserva sintética de un byte en medio de la segunda ventana excluyó la página completa. Cambiar el límite de una solicitud, el enlace de SSMR o la cobertura de CMA hizo que el planificador rechazara el caso y preservara el resultado del llamador. La sonda SEC compilada puede mostrar el número de intervalos y la suma candidata. Dos páginas de esas ventanas pasaron después la prueba física de DXE descrita a continuación.

### Laboratorio de dos páginas en DXE

El perfil `NATIVE_RAM_PAGE_LAB=1` comprueba que el plan actual cubre íntegramente dos ventanas de 16 MiB, una en `0xd0000000` y otra en `0x100000000`. SEC agrega únicamente esas dos ventanas al pool de 64 MiB y a los recursos de arranque ya declarados. BDS selecciona una página convencional de 4 KiB en cada ventana y solicita ambas mediante `AllocateAddress`. Comprueba los HOB, GCD, tipo UEFI y la traducción de escritura por la MMU. Escribe patrones distintos que dependen de la dirección, pide al protocolo CPU limpiar e invalidar la caché de cada página, relee las dos, las libera y vuelve a consultar el mapa UEFI.

El mismo comprobador pasó en QEMU de sistema completo con AAVMF ARM64 y 6 GiB. En el teléfono, el diagnóstico muestra las dos direcciones asignadas, el total de bytes convencionales que vio antes de la primera asignación y el resultado. El temporizador de BDS solicita el reinicio después de 90 segundos. El total convencional corresponde a la memoria libre que UEFI contabiliza en este perfil limitado.

**Resultado físico del 8 de diciembre de 2026.** El CPH2205 mostró `RAM PAGE RESULT=PASS` y el mensaje de liberación de ambas páginas. La prueba verificó una página de 4 KiB en `[0xd0000000, 0xd1000000)` y otra en `[0x100000000, 0x101000000)`. Algunos dígitos de las direcciones y del total convencional se ven borrosos en la fotografía. El resultado y los límites de las ventanas bastan para confirmar que la segunda asignación supera los 4 GiB. Queda pendiente la conciliación del mapa completo.

![Resultado físico de las dos páginas en DXE](images/native-ram-page-lab.jpg)

La prueba empezó en Android con 53 % de batería. Tras el regreso, Fastboot confirmó la escritura del recovery original verificado. ADB confirmó el arranque completo de Android con 54 %.

### Barrido de RAM en DXE

El perfil aislado `NATIVE_RAM_SWEEP_LAB=1` pasa a DXE los intervalos que SEC obtiene en ese arranque. En la captura del CPH2205 suman **3 489 619 968 bytes**. BDS contabiliza por separado las páginas ocupadas por UEFI y solicita por dirección todos los intervalos convencionales con caché de escritura diferida (WB). Antes de escribir, comprueba la cobertura de HOB y GCD y la traducción de escritura de cada página. Conserva todas las asignaciones mientras escribe y relee dos patrones complementarios dependientes de la dirección en cada palabra de 64 bits. Entre escritura y lectura limpia e invalida la caché. El resultado `PASS` exige además que todos los intervalos liberados vuelvan a figurar como memoria convencional.

**Compilación y simulación del 11 de diciembre de 2026.** Se compiló e inspeccionó el firmware ARM64 del OPPO. En QEMU con AAVMF y 6 GiB, el mismo comprobador verificó 32 MiB menos 4 KiB en memoria baja y otros tantos en memoria alta. Una página ocupada dentro del plan y otra en un hueco excluido conservaron sus valores. El invitado pudo continuar hasta `ExitBootServices()`. El perfil del teléfono muestra en KiB el plan, el total verificado a cada lado de 4 GiB, las páginas ya ocupadas y la memoria convencional global al inicio de la prueba.

**Resultado físico del 11 de diciembre de 2026.** La foto del CPH2205 muestra `RAM SWEEP PASS LOW=786392 HIGH=2617068 KIB`. El firmware verificó y liberó **3 403 460 KiB** (3 485 143 040 bytes, 3,246 GiB). Las páginas ya ocupadas sumaron 4 372 KiB. La línea del plan está tapada por la cámara frontal. La suma de los tres contadores da **3 407 832 KiB**, exactamente el plan previsto con el FDT capturado. El total convencional global al inicio fue aproximadamente 3,31 GiB e incluye páginas fuera de las dos ventanas.

La prueba comenzó con 72 % de batería. Tras el regreso a Android, Fastboot confirmó la escritura de los 64 MiB del recovery original verificado. ADB confirmó después el arranque completo de Android con 73 %.

![Contadores de RAM baja y alta y resultado del barrido físico](images/native-ram-sweep-lab.png)

### Alcance pendiente según la captura de Linux

De los 20 intervalos candidatos reconstruidos en PC, dos entran en el barrido. Los otros 18 suman **1 901 076 480 bytes**. Las categorías siguientes permiten volver a comprobar el origen de cada exclusión en el siguiente arranque.

| Ubicación de los candidatos restantes | Intervalos | Bytes | Evidencia que falta para ampliar el plan |
| --- | ---: | ---: | --- |
| Por debajo de `0xc0000000` | 16 | 1 632 362 496 | Resolver las asignaciones vivas dentro de las ventanas compartidas de coprocesadores, conectividad y Wi-Fi. |
| `[0xc0000000, 0xd0000000)` | 1 | 268 435 456 | [Petición dinámica y asignación verificadas en recovery](#primeros-256-mib-del-segundo-banco). Falta validar la entrega en el perfil de EDK2. |
| `[0x1bf000000, 0x1bf044000)` | 1 | 278 528 | Confirmar los límites vivos del final de SSMR y del siguiente recurso antes de probar esas 68 páginas. |

Otros 1 051 754 496 bytes de los 6 GiB instalados quedan fuera del conjunto histórico de candidatos por las exclusiones del comparador. Esas cifras expresan el mapa de la captura. La columna de memoria verificada en el teléfono se obtiene de la pantalla del diagnóstico.

### Cinco intervalos fuera de las reservas dinámicas

El comparador reconstruye todas las posiciones que admite cada una de las cinco solicitudes `no-map`, dadas su longitud, alineación y ventana. Para los 400 MiB de CMA/SSMR contempla cualquier base alineada a 16 MiB en los 6 GiB contiguos, incluso si una asignación cruza el límite entre bancos. Solo las reservas fijas, activas y marcadas `no-map` bloquean una posición posible. La dirección histórica de SSMR sirve para contrastar el inventario. El cálculo admite que cambie en otro arranque. [Asignador del kernel de OPPO](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/0e1e01b9fb281b02d1f50f12ea475d881f3fafd5/drivers/of/of_reserved_mem.c#L118-L169)

En la captura de LK y Linux, 4 093 607 936 bytes candidatos quedan fuera de las cinco solicitudes bajas. Al considerar también CMA quedan cinco intervalos que suman **10 248 KiB**. Los cinco están fuera de las dos ventanas del barrido físico anterior.

| Inicio | Fin exclusivo | KiB candidatos |
| --- | --- | ---: |
| `0x7fa41000` | `0x7fac0000` | 508 |
| `0xbf600000` | `0xbff00000` | 9 216 |
| `0xbff40000` | `0xbff70000` | 192 |
| `0xbfff0000` | `0xbffff000` | 60 |
| `0x1bf000000` | `0x1bf044000` | 272 |

**Comprobación en PC.** Con la opción `--dynamic-coverage`, el comparador Python calcula la unión de las ubicaciones posibles. El planificador C comprueba por separado cada base alineada que podría solaparse con un intervalo candidato. En cada arranque SEC intersecta los cinco intervalos con las páginas libres de LK y aplica las exclusiones del FDT y del firmware. Si una solicitud dinámica aún puede solaparse con una página del plan, rechaza el plan antes de entregarlo a DXE. El planificador reprodujo los cinco intervalos con el FDT capturado. Al retirar individualmente cuatro reservas fijas en la prueba sintética, rechazó el plan en los cuatro casos.

**Compilación y simulación.** Se compiló e inspeccionó el perfil aislado `NATIVE_RAM_SWEEP_LAB=2`. En QEMU ARM64 con 6 144 MiB, DXE verificó 9 972 KiB bajos. AAVMF ya ocupaba los 272 KiB altos y la prueba mantuvo reservada una página baja de 4 KiB. Al ampliar el invitado a 6 208 MiB, DXE verificó 9 972 KiB bajos y los 272 KiB altos. En ambas ejecuciones los contadores coincidieron con una lectura independiente del mapa UEFI, la página ocupada conservó su valor y el invitado llegó a `ExitBootServices()`. Los contadores del CPH2205 se midieron por separado.

**Resultado físico del 11 de diciembre de 2026.** En el teléfono se lee `RAM GAPS PASS LOW=5880 HIGH=0 KIB`. El diagnóstico escribió dos patrones, los releyó y liberó **5 880 KiB bajos**. El contador de páginas ocupadas fue de **4 368 KiB**. La cámara frontal oculta la cifra del plan. La suma visible de 5 880 y 4 368 da los 10 248 KiB previstos en los cinco intervalos, lo que permite atribuir 4 096 KiB ocupados a la zona baja y los otros 272 KiB a la alta. La cobertura física adicional por encima de 4 GiB fue de cero bytes en esta ejecución.

Los dos barridos cubrieron direcciones distintas. El acumulado físico es de **3 409 340 KiB (3,251 GiB)**, con 792 272 KiB bajos y 2 617 068 KiB altos. Las dos páginas del diagnóstico inicial se encuentran dentro de las ventanas del primer barrido. Para evitar contar una misma dirección dos veces, el acumulado usa exclusivamente los contadores de los dos barridos. La cobertura restante depende de identificar el propietario de las páginas en cada arranque y de qué páginas deja libres el firmware.

![Resultado RAM GAPS y contadores físicos del CPH2205](images/native-ram-gaps-lab.png)

La prueba comenzó con 75 % de batería. Fastboot confirmó la escritura de la copia original verificada en recovery. Después de la restauración, ADB verificó el arranque completo de Android con 76 %.

### Ubicación de las seis solicitudes de Linux

El comparador reconstruye la asignación descendente de `memblock` a partir de los dos bancos, las reservas fijas activas, las reservas de cabecera del FDT, el búfer del FDT entregado por LK, el initrd y el intervalo de la imagen del kernel observado en `iomem`. El kernel ordena los nodos reservados antes de asignarles memoria. Las solicitudes dinámicas inicialmente comparten base y tamaño cero para esa ordenación. El comparador ensaya los 720 órdenes posibles y contrasta el resultado con los huecos del mapa final. Para CMA exige cobertura de RAM reservada y, si se proporciona el registro histórico, la base y el tamaño publicados por el controlador SSMR. [Inicialización ARM64](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/0e1e01b9fb281b02d1f50f12ea475d881f3fafd5/arch/arm64/mm/init.c#L430-L445) · [Orden de las reservas](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/0e1e01b9fb281b02d1f50f12ea475d881f3fafd5/drivers/of/of_reserved_mem.c#L197-L269) · [Búsqueda descendente](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/0e1e01b9fb281b02d1f50f12ea475d881f3fafd5/mm/memblock.c#L188-L209)

**Resultado sobre la captura de Linux del CPH2205.** Los 720 órdenes completaron las seis asignaciones y generaron dos distribuciones distintas. Una sola coincide exactamente con los cinco huecos observados y con la asignación histórica de SSMR. La tabla muestra las bases inferidas para ese arranque. La columna de LK se obtiene independientemente de sus registros libres y de propietarios.

| Solicitud | Inicio | Fin exclusivo | Estado en el inventario de LK capturado |
| --- | --- | --- | --- |
| ADSP | `0x7e800000` | `0x7f800000` | Coincide completamente con el búfer del logo de LK |
| SCP | `0x8f000000` | `0x8f380000` | Libre en LK |
| SSPM compartida | `0x9faf0000` | `0xa0000000` | Libre en LK |
| Conectividad | `0xbe000000` | `0xbe400000` | Libre en LK |
| Wi-Fi | `0xbf000000` | `0xbf600000` | Libre en LK |
| CMA/SSMR | `0x1a6000000` | `0x1bf000000` | Libre en LK |

Los dos órdenes relativos de Wi-Fi y conectividad cambian el reparto entre sus ventanas. Al apartar todos los bytes de ambas distribuciones se excluyen otros 2 MiB de los candidatos históricos, en `[0xbe400000, 0xbe600000)`. Quedan **5 388 599 296 bytes candidatos** (5,019 GiB). La sonda de inventario SEC contrasta estos intervalos con los bloques libres y las exclusiones del arranque en curso. También cuenta cuántas de las cinco asignaciones históricamente libres siguen íntegramente libres y comprueba el nombre, la base y el tamaño del propietario del antiguo búfer del logo.

**Comprobación en PC.** La implementación C reprodujo 2 640 592 KiB bajos y 2 621 712 KiB altos con el FDT capturado, tanto en el host con ASan/UBSan como en QEMU de espacio de usuario AArch64. La sonda ARM64 se compiló e inspeccionó. Produce contadores y termina en SEC antes de construir el mapa ampliado. La entrega de esas páginas a DXE requiere que el firmware preserve las reservas y compruebe el mapa UEFI de ese mismo arranque. Con un SO que recibe un DT, la especificación asigna al SO la gestión de las solicitudes dinámicas después de salir de los servicios de arranque. [Devicetree y mapa UEFI](https://devicetree-specification.readthedocs.io/en/latest/chapter3-devicenodes.html#reserved-memory-and-uefi)

**Lectura en el OPPO el 11 de diciembre de 2026.** SEC mostró `LK LINUX COMPARISON=SUCCESS`. Los cinco intervalos que Linux había reservado en la captura previa seguían íntegros en los bloques libres de LK antes de arrancar Linux (`LK CLAIMS FREE=5/5`). El sexto, ADSP, coincidió en base y tamaño con el búfer del logo registrado por LK (`LOGO MATCHES ADSP=1`). Con las exclusiones aplicadas, SEC contó **2 640 592 KiB por debajo de 4 GiB y 2 621 712 KiB por encima**, en total **5 262 304 KiB (5,019 GiB)**. Son las mismas cifras obtenidas en PC. Esta sonda leyó las tablas del arranque. Los barridos previos verificaron con escritura y lectura **3 409 340 KiB** dentro de ese conjunto. Fastboot confirmó la restauración del recovery original y ADB confirmó el arranque completo de Android con 80 % de batería.

![Pantalla de SEC en el OPPO con cinco intervalos libres, coincidencia con ADSP y los contadores de RAM baja y alta](images/native-lk-claims-review.png)

### Mapa de RAM reconstruido en PC

El comparador valida las dos codificaciones (LK little-endian y celdas FDT big-endian), los tamaños de tabla, la pertenencia de cada intervalo a su banco y los solapamientos. Cruza **14 extensiones libres de LK** con la RAM de nivel superior de Linux. Excluye 23 reservas de propietarios de LK, `memreserve`, reservas fijas, TEE/LCA, imagen, pool inicial, initrd y recursos hijos de `iomem`. En esta captura quedan 20 intervalos candidatos, con **5 390 696 448 bytes** en total y **2 684 633 088 bytes** por encima de 4 GiB. Hay seis solicitudes dinámicas y un nodo vacío conocido. Una prueba del planificador C conserva ambas páginas de una reserva que cruza el límite de 4 GiB, mantiene los bits altos de los intervalos y rechaza una ventana situada en un hueco entre bancos. Los candidatos sirven para comparar arranques. Publicarlos como memoria convencional requiere resolver el mapa vivo y las reservas pendientes.

### RAM para el sistema operativo

La referencia física es el `MemTotal` de Android de fábrica en este CPH2205, **5 746 096 KiB** (5,480 GiB). Es el total de RAM utilizable que contabiliza el kernel. Para Windows u otro sistema arrancado con EDK2, la comparación requiere el total físico utilizable que informe el sistema arrancado en el teléfono. Los bytes que estaban libres en el instante de una medición se anotan por separado. [MemTotal en la documentación del kernel](https://docs.kernel.org/filesystems/proc.html#meminfo)

El comparador con `--replay-linux` desglosa los dos bancos de la captura en `rank_accounting_bytes`. Carga cada dirección a la primera fila aplicable para que una reserva compartida por LK, el FDT y Linux cuente una sola vez.

| Uso o procedencia en la captura del CPH2205 | KiB |
| --- | ---: |
| Reservas fijas activas del FDT con `no-map` | 136 904 |
| Otras reservas fijas activas del FDT | 516 |
| CMA de SSMR en la distribución reconstruida | 409 600 |
| Otras cinco solicitudes dinámicas | 35 392 |
| Exclusión adicional para el orden alternativo de Wi-Fi y conectividad | 2 048 |
| Restante atribuido a propietarios de LK | 330 240 |
| Otros bloques excluidos por el arranque o los recursos de Linux | 114 452 |
| Candidatos comunes a LK y Linux tras las exclusiones | 5 262 304 |
| **RAM física instalada** | **6 291 456** |

La diferencia entre candidatos y la referencia de Android es **483 792 KiB (472,45 MiB)**. Los propietarios de LK requieren una comprobación individual del momento en que dejan de usar sus páginas. El FDT marca la CMA de SSMR como reutilizable y la vincula al controlador de memoria de confianza. Su disponibilidad para otro SO depende de cómo ese SO coordine el uso de la región con su propietario. El inventario de LK por sí solo no demuestra esa coordinación.

**Búferes devueltos por LK.** El comparador acepta un registro histórico local mediante `--lk-release-log`. En la captura del CPH2205, 16 de los 23 propietarios iniciales conservan una reserva final en el FDT con el mismo nombre, intervalo y atributo de mapeo. El registro contiene la devolución de los otros siete búferes, seguida del control de integridad de LK y el salto al kernel. La dirección del kernel y el intervalo del initrd coinciden con la captura. La secuencia aparece dos veces en el registro y se contabiliza una sola vez para el cálculo de memoria.

Los siete búferes suman **346 624 KiB**. De ellos, 16 384 KiB del logo ya están atribuidos al ADSP en la tabla anterior. Al cruzar los búferes con la RAM ordinaria de Android y apartar las reservas, el FDT, la imagen de EDK2, su memoria inicial y el initrd, quedan **218 640 KiB** históricos. Se reparten entre el espacio de trabajo de LK (131 072 KiB), el búfer de ramdisk (65 208), el del kernel (16 216), LK (4 096) y los argumentos del preloader (2 048). Cada página restante coincide con al menos una ubicación permitida para una solicitud dinámica. En los 2 048 KiB de argumentos, la única solicitud posible es la memoria compartida del SSPM. Para incorporar páginas al mapa EFI hace falta conocer la ubicación efectiva de las reservas en ese arranque. El primer arranque físico de Linux midió **3 307 060 KiB**.

La medición de entrega utiliza el mapa cuya clave aceptó `ExitBootServices()`. Cuenta por separado la RAM convencional, el código y los datos de servicios de arranque, y el código y los datos del cargador. Los datos del cargador siguen ocupados mientras se usen. El contador se limita a memoria volátil de propósito general con capacidad de caché WB y desglosa la suma por debajo y por encima de 4 GiB. El kernel puede descontar memoria propia o gestionar otras regiones de acuerdo con sus controladores. [Uso de los tipos de memoria al salir de UEFI](https://uefi.org/sites/default/files/resources/UEFI%20Spec%202_6_C%20Aug%2031%20with%20password.pdf#page=239)

**Ejecución en QEMU ARM64 con AAVMF.** Con 6 144 MiB de RAM, el mapa aceptado entregó 6 254 032 KiB convencionales, 30 760 KiB de servicios de arranque y 1 020 KiB del cargador. Por dirección física fueron 3 145 728 KiB bajos y 3 140 084 KiB altos. Al elevar la RAM del invitado a 6 208 MiB, solo aumentó la cuenta convencional, en exactamente 65 536 KiB, todos altos. Después de salir de los servicios de arranque, el cargador leyó y reescribió una página propia de servicios de arranque en memoria baja y otra de datos del cargador en memoria alta. En las dos ejecuciones funcionó también `GetTime()` de runtime. Las secciones siguientes documentan la entrega del mapa EFI y el total que vio Linux en dos arranques físicos distintos del OPPO.

### RAM baja y alta en el perfil de arranque desde microSD

El perfil opcional `NATIVE_OS_RAM_LAB=1` permite que una aplicación EFI cargada desde microSD use las dos ventanas grandes y los cinco tramos revisados en los barridos. SEC calcula la intersección con las páginas libres de LK en ese arranque. Comprueba las reservas fijas, las solicitudes dinámicas y el espacio de SSMR antes de construir los HOB de memoria y las traducciones de la MMU. Exige páginas libres en ambas ventanas grandes. El perfil histórico de microSD usa una ventana adicional que termina en la dirección física de 4 GiB.

**Resultado en PC con la captura del CPH2205.** El mismo planificador C, ejecutado con ASan y UBSan en el host y como binario AArch64 bajo QEMU, produjo siete intervalos disjuntos. Sumaron **796 368 KiB bajos + 2 621 712 KiB altos = 3 418 080 KiB de RAM adicional**. El pool inicial de 64 MiB se contabiliza por separado. Se compilaron e inspeccionaron las dos variantes ARM64, con y sin tablas ACPI. Con datos sintéticos se comprobó que los huecos pequeños por sí solos no permiten sustituir una ventana grande ausente y que retirar una reserva fija que separa un hueco de una asignación dinámica invalida el plan.

**Alcance físico.** Los dos barridos previos del teléfono comprobaron con patrones 3 409 340 KiB en esas direcciones. Los 8 740 KiB de diferencia corresponden a páginas ocupadas durante aquellos barridos. La distribución de páginas ocupadas puede cambiar al cargar otra aplicación. La aplicación integrada y el arranque posterior desde microSD permiten comparar la entrega EFI y el `MemTotal` de Linux en dos ejecuciones físicas. [Compilación del perfil](BUILD.md#ram-baja-y-alta-para-aplicaciones-efi-en-microsd)

### RAM entregada a una aplicación EFI integrada

BDS carga `RamHandoff` desde el volumen de firmware con el perfil `NATIVE_RAM_HANDOFF_LAB=1`. SEC utiliza el plan de siete intervalos descrito arriba. La aplicación obtiene el mapa EFI, cuenta páginas de uso general con atributo WB y llama a `ExitBootServices` con la clave de esa lectura. Si la clave caduca, repite la lectura y el recuento. Tras la aceptación dibuja los resultados directamente en el framebuffer y solicita un reinicio en frío a los 60 segundos.

**QEMU AArch64 con AAVMF.** El ejecutable de la prueba coincidió byte por byte con el incluido en el FD del CPH2205. Se leyeron los valores en la pantalla emulada y se observó el evento de reinicio solicitado por el invitado en ambos arranques.

| RAM de QEMU | Baja (KiB) | Alta (KiB) | Convencional (KiB) | Servicios de arranque (KiB) | Cargador (KiB) | Total (KiB) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 5 GiB | 3 145 728 | 2 088 436 | 5 209 332 | 24 688 | 144 | 5 234 164 |
| 6 GiB | 3 145 728 | 3 137 012 | 6 257 908 | 24 688 | 144 | 6 282 740 |

**Ejecución física en el CPH2205.** La fotografía de la pantalla muestra `EFI HANDOFF ACCEPTED` y **3 489 936 KiB (3,328 GiB)**. La aplicación del volumen de firmware llegó al punto posterior a `ExitBootServices`. Ambas sumas del mapa coinciden.

| Baja (KiB) | Alta (KiB) | Convencional (KiB) | Servicios de arranque (KiB) | Cargador (KiB) | Total (KiB) |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 870 336 | 2 619 600 | 3 478 772 | 11 020 | 144 | 3 489 936 |

Baja y alta dividen el mismo total en el límite de 4 GiB. Las otras tres columnas lo dividen por tipo EFI. El sistema operativo puede conservar parte de esas páginas para su cargador y sus estructuras internas. El arranque físico posterior midió el total dentro del kernel. [Medición física en Linux](#memtotal-de-linux-en-el-cph2205)

### RAM contabilizada por Linux tras un arranque EFI

Se arrancó Linux ARM64 `6.12.117+deb13-arm64` mediante AAVMF de Debian (`2025.02-8+deb13u1`) en una máquina `virt` de QEMU 10.0.13 con 6 144 MiB. Se usaron el mismo kernel, el mismo initramfs y páginas de 4 KiB en los tres arranques. Un programa en el invitado leyó `MemTotal` y `CmaTotal` de `/proc/meminfo` después de `ExitBootServices()`. La única variable fue cómo el árbol de dispositivos describía un intervalo de 400 MiB a partir de la dirección física del invitado `0x140000000`.

| Descripción del intervalo en el invitado | MemTotal (KiB) | CmaTotal (KiB) |
| --- | ---: | ---: |
| RAM ordinaria | 6 061 404 | 65 536 |
| Reserva fija con `no-map` | 5 652 600 | 65 536 |
| `shared-dma-pool` con `reusable` | 6 061 400 | 475 136 |

Con la región reutilizable, Linux contabilizó 408 800 KiB más de RAM utilizable que con la reserva fija. La CMA creció 409 600 KiB y ya está incluida en `MemTotal`. En el CPH2205, la región SSMR de ese tamaño tiene un controlador de memoria de confianza. Sigue pendiente demostrar cómo el sistema arrancado mediante EDK2 coordina su uso con ese controlador y medir el total en el teléfono.

Para reproducir la comparación, ejecutar `bash scripts/test_linux_memory_handoff.sh /ruta/al/Image` en Linux con QEMU AArch64, AAVMF, GCC cruzado para AArch64 con libc estática, dtc, fdtput, cpio, gzip y Python 3. El script conserva los registros de las tres políticas y del cuarto arranque con 31 intervalos bajos reservados. Se usó el kernel ARM64 del instalador Debian trixie `20250803+deb13u8`, SHA-256 `0c57da85c644612106cba32d3528151c73b752ad72eb0f20b898f677406e5e65`. [Sumas de Debian para el instalador](https://deb.debian.org/debian/dists/trixie/main/installer-arm64/20250803+deb13u8/images/SHA256SUMS)

En otra prueba, la Shell de AAVMF cargó el EFI stub desde un volumen FAT con las rutas y opciones del perfil de microSD. Linux leyó su propio `MemTotal` y lo mostró en `/dev/fb0`. Con 4 096 MiB de RAM virtual reportó **4 004 204 KiB** y con 6 144 MiB reportó **6 058 344 KiB**. En ambos casos `CmaTotal` fue 65 536 KiB, el tamaño de página fue 4 KiB, hubo un núcleo en línea y QEMU observó el reinicio solicitado por el invitado. Estos valores corresponden a la máquina virtual. [Reproducir la medición](BUILD.md#medición-de-memtotal-en-linux-desde-microsd)

La configuración inspeccionada del kernel del recovery de fábrica del CPH2205 incluye CMA y páginas de 4 KiB, con EFI desactivado. El perfil de microSD emplea el kernel Debian ARM64 con entrada EFI, ACPI y el mapa conservador de LK.

### MemTotal de Linux en el CPH2205

La primera fotografía muestra las tablas ACPI instaladas, el controlador MSDC1 en cuatro bits a 13 MHz y la lectura de la cabecera ARM64 de `\EFI\OPPO\RAMLAB\LINUX.EFI`. La segunda muestra los datos que el programa de diagnóstico leyó dentro de Linux en el teléfono.

| Contador | KiB | Alcance |
| --- | ---: | --- |
| Mapa EFI aceptado | 3 489 936 | Aplicación EFI integrada, ejecución anterior |
| `MemTotal` de Linux | 3 307 060 | Linux iniciado por EDK2 desde la microSD |
| `CmaTotal` de Linux | 65 536 | Incluido en el total anterior |
| `MemTotal` de Android de fábrica | 5 746 096 | Referencia física para el port |

Linux mostró páginas de 4 096 bytes, un núcleo en línea y arranque EFI con ACPI. El núcleo único se seleccionó para esta medición. La diferencia entre las dos ejecuciones de laboratorio es de 182 876 KiB. Atribuirla a estructuras del kernel, reservas o cambios en el mapa requiere medir el mapa EFI y los contadores del kernel en el mismo arranque.

El teléfono entró en la prueba con 73 % de batería. Fastboot confirmó la restauración del recovery original y Android completó el arranque con 74 %. Se retiraron los dos archivos del diagnóstico tras comprobar sus hashes y se verificó la presencia del cargador EFI de la microSD.

Linux alcanzó el **57,6 %** del `MemTotal` de fábrica. La diferencia frente a Android es de **2 439 036 KiB (2,326 GiB)**. Para reducirla hay que identificar qué intervalos adicionales puede entregar LK en cada arranque y conservar las páginas reservadas.

En una comprobación adicional del FDT en PC, usar **todas** las reservas fijas activas como barreras para las seis solicitudes dinámicas dio los mismos 10 248 KiB que el cálculo con las reservas fijas `no-map`. Incluir también la primera página de la imagen nativa en `0x40080000` añadiría 512 KiB justo por debajo. El port entrega la imagen como `EfiBootServicesCode`. El SO puede reutilizar esas páginas después de `ExitBootServices`, por lo que ese supuesto no sirve como garantía permanente para ampliar el perfil actual.

### Mapa EFI y MemTotal en el mismo arranque

El perfil de Linux desde microSD activa `efi=debug`. El kernel ARM64 registra los parámetros del mapa EFI y sus descriptores durante el arranque. El diagnóstico lee ese registro, comprueba que contiene todos los descriptores y los cuenta con `OppoCountOsMemory`, la función que usa la aplicación EFI integrada. Compara los resultados con `MemTotal` del mismo kernel. La salida pública contiene únicamente los contadores. [Lectura del mapa en Linux ARM64](https://github.com/torvalds/linux/blob/v6.12/drivers/firmware/efi/efi-init.c#L147-L194) · [Parámetros que registra el kernel](https://github.com/torvalds/linux/blob/v6.12/drivers/firmware/efi/fdtparams.c#L56-L76)

| RAM de QEMU | EFI bajo (KiB) | EFI alto (KiB) | EFI total (KiB) | MemTotal (KiB) | Diferencia (KiB) |
| --- | ---: | ---: | ---: | ---: | ---: |
| 4 GiB | 3 145 728 | 1 039 852 | 4 185 580 | 4 004 204 | 181 376 |
| 6 GiB | 3 145 728 | 3 137 004 | 6 282 732 | 6 058 344 | 224 388 |

AAVMF arrancó los archivos desde FAT. El test leyó los contadores del framebuffer y observó el reinicio del invitado en las dos configuraciones. En ambas, Linux incluyó 65 536 KiB de CMA en `MemTotal`. El incremento de 2 GiB del invitado apareció íntegramente en la parte alta de EFI. La diferencia de la última columna mide cuánta RAM separa ambas cuentas. Atribuirla a un uso concreto del kernel requiere evidencia adicional.

**CPH2205, 11 de diciembre de 2026.** La primera foto del arranque muestra que EDK2 instaló ACPI y leyó el encabezado ARM64 de `LINUX.EFI` desde la microSD, con cuatro bits a 13 MHz. La segunda muestra `LINUX EFI RAM MEASURED` y los contadores que Linux leyó durante ese arranque.

| Contador en la pantalla del OPPO | KiB |
| --- | ---: |
| EFI por debajo de la dirección de 4 GiB | 870 336 |
| EFI desde la dirección de 4 GiB | 2 619 588 |
| **EFI total de propósito general** | **3 489 924** |
| **Linux `MemTotal`** | **3 307 056** |
| Linux `CmaTotal` (incluido en `MemTotal`) | 65 536 |

Las dos partes del mapa EFI suman exactamente el total. En ese mismo arranque, **182 868 KiB (178,58 MiB)** separan el recuento EFI del de Linux. Frente a los 5 746 096 KiB de Android quedan **2 439 040 KiB** de diferencia. De ellos, **2 256 172 KiB (92,5 % de la diferencia)** ya separan la referencia de Android de la RAM que cuenta el mapa EFI. El inventario físico anterior identificó 2 640 592 KiB candidatos bajos y 2 621 712 KiB altos. Al comparar esos contadores con los de EFI, la mayor diferencia está por debajo de la dirección de 4 GiB. Esa comparación entre ejecuciones orienta la revisión de los intervalos bajos. Cada ampliación requiere verificar sus propietarios en el arranque correspondiente.

El teléfono inició la prueba con 79 % de batería. Tras su regreso a Android, Fastboot confirmó la escritura del recovery original y ADB verificó el arranque completo con 80 %. Se comprobaron los hashes de los dos archivos temporales antes de retirarlos y se verificó que el cargador EFI de la microSD seguía presente.

### 310 MiB del primer banco condicionados por SSMR

**Capturas del CPH2205.** En el primer banco se identificaron 31 intervalos adicionales de 10 MiB en la intersección de las páginas libres de LK y la RAM ordinaria de Android. Quedan fuera de todas las posiciones posibles de las cinco solicitudes dinámicas bajas. Son los últimos 10 MiB de cada bloque de 16 MiB entre `0xa0000000` y `0xbf000000` (fin exclusivo). A partir de `0xa0000000`, las ventanas de SSPM, ADSP y SCP ya terminaron. Conectividad y Wi-Fi parten de bases alineadas a 16 MiB y ocupan a lo sumo los primeros 6 MiB de cada bloque. El cálculo comprueba cada solicitud con su propia alineación.

Los 31 intervalos suman **317 440 KiB**. Una CMA móvil de 400 MiB podría solaparse con ellos. En la captura histórica, el controlador SSMR identificó su reserva en `[0x1a6000000, 0x1bf000000)`. El comparador verifica el enlace FDT entre el controlador y la reserva y aparta también la ventana singular `alloc-range`. Un registro del controlador SCP corrobora por separado la base `0x8f000000` y la longitud `0x380000` que predice la reconstrucción de Android. Los 31 tramos forman parte del inventario candidato de 5,019 GiB. La [prueba conjunta posterior](#entrega-de-las-31-franjas-a-linux) comprobó en el OPPO el mapa de SSMR y las 31 franjas en un mismo arranque. [Lectura de la reserva por SSMR en el kernel de OPPO](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/0e1e01b9fb281b02d1f50f12ea475d881f3fafd5/drivers/misc/mediatek/trusted_mem/ssmr/memory_ssmr.c#L367-L394)

**Linux ARM64 en QEMU con AAVMF y árbol de dispositivos.** Con la misma CMA alta en ambos arranques, Linux registró los 31 intervalos como `no-map` en uno y los recibió como RAM en el otro. El ensayo comprobó las 31 parejas de direcciones en el registro del kernel.

| Estado de los 31 intervalos | MemTotal (KiB) | CmaTotal (KiB) |
| --- | ---: | ---: |
| Reservados | 5 744 560 | 475 136 |
| Habilitados | 6 061 400 | 475 136 |

La diferencia medida en el invitado fue de **316 840 KiB**. En el teléfono la última medición física sigue siendo **3 307 056 KiB** con el perfil de siete intervalos.

### Reserva de SSMR en el mapa EFI que recibe Linux

El perfil de RAM para sistemas operativos comprueba que las tablas de LK de ese arranque cubren por completo el intervalo histórico de SSMR, `[0x1a6000000, 0x1bf000000)`. SEC lo describe como recurso reservado en un HOB. El diagnóstico de Linux cuenta los KiB con tipo `EfiReservedMemoryType` dentro de ese intervalo. El contador mide la exclusión en el mapa que recibió el kernel. La ubicación que emplea el controlador de memoria de confianza es una comprobación aparte. En Android, ese controlador obtiene la reserva mediante la propiedad `memory-region` del árbol de dispositivos. [Consulta de la reserva en el controlador de OPPO](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/0e1e01b9fb281b02d1f50f12ea475d881f3fafd5/drivers/misc/mediatek/trusted_mem/ssmr/memory_ssmr.c#L367-L393)

**QEMU ARM64 con AAVMF, ACPI y 7 GiB.** Una aplicación EFI de prueba solicitó páginas reservadas en la base histórica antes de arrancar Linux. El control arrancó directamente desde la Shell. Se leyeron los contadores en la pantalla del invitado y se observó su reinicio en las tres ejecuciones.

| Reserva solicitada | Reserva leída por Linux (KiB) | EFI general alta (KiB) | EFI general total (KiB) | Linux `MemTotal` (KiB) |
| --- | ---: | ---: | ---: | ---: |
| 0 MiB | 0 | 4 185 580 | 7 331 308 | 7 088 480 |
| 200 MiB | 204 800 | 3 980 780 | 7 126 508 | 6 884 080 |
| 400 MiB | 409 600 | 3 775 980 | 6 921 708 | 6 679 680 |

Los tres arranques registraron 3 145 728 KiB de RAM EFI baja y 65 536 KiB de CMA de Linux. En el PC se compiló e inspeccionó el firmware ARM64. El planificador ejecutado con la captura del teléfono entregó los siete intervalos ya revisados.

**Comprobación independiente con Android de fábrica.** Dos líneas consecutivas del registro histórico del CPH2205 identifican primero la base y el tamaño de la reserva y después su asignación al dispositivo `trusted_mem ssmr`. El kernel de OPPO emite la segunda línea cuando la inicialización de la región para ese dispositivo devuelve éxito. El inspector cruzó los dos mensajes con el enlace único `memory-region` en el árbol capturado y con los 400 MiB de RAM reservados en `iomem`. Su campo `stock_consumer_attachment_observed` registra esa observación histórica. La prueba con Linux por EFI que figura a continuación mide qué intervalo recibió como reservado en otro arranque. [Asignación al dispositivo en el kernel de OPPO](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/0e1e01b9fb281b02d1f50f12ea475d881f3fafd5/drivers/of/of_reserved_mem.c#L321-L352)

**Ejecución física en el CPH2205.** La primera fotografía muestra que EDK2 instaló ACPI y abrió el kernel ARM64 desde la microSD con cuatro bits a 13 MHz. La segunda muestra `SSMR RESERVED KIB 409600`. Linux recibió los 400 MiB completos de ese intervalo como memoria EFI reservada.

| Contador del mismo arranque físico | KiB |
| --- | ---: |
| EFI general baja | 870 336 |
| EFI general alta | 2 619 588 |
| EFI general total | 3 489 924 |
| Linux `MemTotal` | 3 307 056 |
| Linux `CmaTotal` | 65 536 |

El mapa EFI de propósito general y el total utilizable de Linux coincidieron con los del arranque físico anterior. Los 310 MiB candidatos del primer banco siguen pendientes de validación. Esta ejecución demuestra la exclusión que recibió el kernel. La coordinación con el propietario de la memoria y la prueba de las páginas adicionales son pasos posteriores.

La prueba comenzó con 82 % de batería. Fastboot confirmó la escritura del recovery original y Android completó el arranque con 83 %. Tras montarse la microSD se verificaron los hashes de los dos archivos temporales, se retiraron y se comprobó el cargador EFI que ya estaba en la tarjeta.

### Identificación de la CMA asignada al dispositivo en Linux

El observador `ram_owner_observer` consulta un dispositivo de plataforma con el bloqueo del dispositivo adquirido. Comprueba el controlador asociado, resuelve el enlace `memory-region` y compara el área CMA del dispositivo con la que Linux inicializó para esa región reutilizable. Solo informa la base y el tamaño cuando ambas referencias coinciden. La consulta lee metadatos del kernel. El controlador CMA de referencia de OPPO realiza esa misma asignación durante la inicialización del dispositivo. [Asignación y liberación de CMA en el kernel de OPPO](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/0e1e01b9fb281b02d1f50f12ea475d881f3fafd5/kernel/dma/contiguous.c#L229-L245)

**Configuración del teléfono inspeccionada en PC.** En las copias originales de `boot` y `recovery` del CPH2205, la configuración integrada del kernel indica `CONFIG_MTK_SSMR=y`, `CONFIG_DMA_CMA=y`, `CONFIG_OF_RESERVED_MEM=y` y `CONFIG_EFI=n`. Ambos kernels exigen firma y versiones de símbolos para módulos. El diagnóstico actual arranca otro kernel por EFI y ACPI. Para obtener una lectura física de la asignación hará falta un arranque que ejecute el controlador de la placa y permita observar su región en esa misma sesión.

**Cuatro arranques de Linux ARM64 en QEMU.** AAVMF entregó al kernel Debian `6.12.117+deb13-arm64` el árbol de dispositivos de una máquina de 7 GiB. Linux asignó ambos pools dinámicos en los cuatro arranques. En los cuatro reportó 7 091 540 KiB en `MemTotal` y 491 520 KiB en `CmaTotal`. El observador identificó el enlace de cada arranque aun cuando esos dos contadores eran idénticos.

| Estado del dispositivo sintético | Resultado del observador | Búfer DMA del consumidor |
| --- | --- | --- |
| Controlador asociado al pool alto | Base `0x1a6000000`, 400 MiB | 64 KiB asignados y liberados dentro del pool alto |
| Controlador asociado al pool bajo | Base `0xa0000000`, 16 MiB | 64 KiB asignados y liberados dentro del pool bajo |
| Controlador presente, propiedad `memory-region` ausente | `NO MATCH` | Ninguna solicitud |
| El árbol apunta al pool alto, controlador sin cargar | `NO DRIVER` | Ninguna solicitud |

El ensayo se reproduce en PC con `bash scripts/test_linux_cma_consumer.sh /ruta/Image /ruta/headers-arm64`. Requiere AAVMF, QEMU AArch64, dtc con herramientas de overlays, cpio, GCC cruzado y el árbol de compilación de módulos correspondiente a ese kernel. El script genera un initramfs y ejecuta las máquinas sin disco. El consumidor que solicita y libera el búfer solo se enlaza al dispositivo sintético de QEMU.

**Comprobación de compilación para MT6779.** La rama pública Android 13 del F19 anuncia Linux 4.19.191, la misma versión base que se identificó en la imagen original de recovery del CPH2205. Al preparar esa rama con la configuración del teléfono, `olddefconfig` se detuvo en `arch/arm64/kernel/rootguard/Kconfig`. El enlace apunta a `vendor/oplus/kernel/secureguard/rootguard/` y el repositorio complementario de esa revisión carece del directorio. Queda pendiente la compilación del observador para el kernel del teléfono. [Kernel de referencia](https://github.com/oppo-source/android_kernel_oppo_mt6779/tree/235dfa346382bc864a73f37d2753cd491a072570) · [Árbol complementario de OPPO](https://github.com/oppo-source/android_kernel_modules_oppo_mt6779/tree/254995e7a3b5c911836c70ffea7f7c5fec55369a/vendor/oplus/kernel)

### Reserva EFI y ubicación de la CMA en el mismo arranque virtual

En QEMU ARM64 con 7 GiB, AAVMF y Linux 6.12.117, la aplicación EFI apartó 400 MiB en la dirección alta usada en la captura de Android. Linux leyó su mapa EFI y el observador consultó el área CMA asignada al dispositivo virtual en ese mismo arranque. El control arrancó sin la reserva EFI. Se mantuvieron el kernel, el initramfs y la segunda área CMA de 16 MiB en las cuatro pruebas.

| Solicitud de 400 MiB del dispositivo virtual | Reserva EFI alta medida | Base asignada al dispositivo | `CmaTotal` | Solapamiento con los 310 MiB candidatos |
| --- | ---: | --- | ---: | ---: |
| Solo la ventana alta, control | 0 MiB | `0x1a6000000` | 480 MiB | 0 MiB |
| Solo la ventana alta, con reserva EFI | 400 MiB | Falló la asignación del área | 80 MiB | Sin asignación que comparar |
| Ventana alta y alternativa baja | 400 MiB | `0xa1000000` | 480 MiB | 250 MiB |
| Sin restricción de ubicación | 400 MiB | `0x1de000000` | 480 MiB | 0 MiB |

En los tres casos con área asignada, el dispositivo virtual solicitó y liberó 64 KiB dentro de ella. La alternativa baja coincidió con 25 de los 31 intervalos candidatos. La alternativa sin restricción quedó por encima de la dirección final de la RAM del CPH2205. Ambas ubicaciones dieron los mismos contadores de reserva EFI y de CMA total en el invitado. La base asignada permite distinguir qué páginas se solapan.

Para reproducir los cuatro controles de enlace y estas cuatro pruebas adicionales, ejecutar `bash scripts/test_linux_cma_consumer.sh /ruta/Image /ruta/headers-arm64 --efi-reservation`. Esta opción utiliza también Clang, LLD y los encabezados de EDK2 en `third_party/edk2` o en `EDK2_HEADERS`. Los resultados corresponden al dispositivo sintético de QEMU. En el OPPO queda pendiente medir la asignación del controlador de placa en el arranque que entregue los 310 MiB.

### Alcance de una CMA contigua según el mapa EFI

El diagnóstico de Linux calcula qué franjas podría alcanzar una solicitud de 400 MiB alineada a 16 MiB si se añadieran las 31 franjas candidatas al mapa EFI de ese arranque. Trabaja sobre una copia de los descriptores. Conserva los huecos exteriores y las reservas EFI explícitas. Para calcular un límite superior, admite todos los demás tipos de descriptor, incluso memoria de runtime y MMIO. El cálculo solo consulta metadatos.

* `GAPS ABSENT KIB` cuenta las páginas candidatas que carecen de descriptor. Una página con descriptor reservado queda fuera de esta cuenta y sigue bloqueando la proyección.
* `CMA REACH UNION KIB` cuenta los KiB candidatos que podría cubrir al menos una ubicación posible. Una asignación necesita 25 bloques contiguos completos de 16 MiB. La unión cuenta cada franja una vez e incluye ubicaciones que se excluyen entre sí.

| Entrada del cálculo | Candidatos sin descriptor | Unión alcanzable |
| --- | ---: | ---: |
| Modelo en PC de las siete extensiones del plan obtenido del FDT del CPH2205, la imagen y el pool inicial | 317 440 KiB | 0 KiB |
| Linux en QEMU con 7 GiB y la reserva EFI alta de 400 MiB | 0 KiB | 317 440 KiB |
| Mismo control en QEMU, reservando además una página al comienzo de cada uno de los 31 bloques bajos | 0 KiB | 0 KiB |
| QEMU con 7 GiB, los mismos 400 MiB altos reservados y solo la primera franja baja de 10 MiB reservada | 0 KiB | 307 200 KiB |
| Linux en QEMU con 1536 MiB de RAM, que termina justo antes de los bloques candidatos | 317 440 KiB | 0 KiB |
| Linux en QEMU con 1803 MiB de RAM, que termina a mitad de la franja 17 | 148 480 KiB | 153 600 KiB |
| Mismo invitado de 1803 MiB con la primera franja de 10 MiB reservada por EFI | 148 480 KiB | 0 KiB |

Se comprobó el modelo del FDT en el host con ASan/UBSan y en AArch64 emulado. En las máquinas virtuales completas se leyeron los contadores en el framebuffer de Linux y se verificó el reinicio. Al reservar la primera franja en el invitado de 1803 MiB, la memoria EFI de propósito general bajó exactamente 10 240 KiB. Las páginas sin descriptor siguieron sumando 145 MiB (14 franjas completas y media franja). Esa reserva cortó todas las ubicaciones contiguas que antes alcanzaban candidatos.

El invitado de 1536 MiB produjo las mismas dos cifras que el modelo de la placa aun cuando **todos los candidatos quedaban fuera de su RAM física**. Al interpretar el **mapa EFI final del teléfono**, hace falta cotejar esos contadores con los bancos que reporta LK y con los propietarios de las páginas. Una unión de cero excluiría una asignación contigua posterior que respete el mapa proyectado. La propiedad anterior a esa entrega sigue requiriendo evidencia de la placa.

**CPH2205, 12 de diciembre de 2026.** EDK2 abrió `LINUX.EFI` desde la microSD con cuatro bits a 13 MHz. Linux mostró `GAPS ABSENT KIB 317440` y `CMA REACH UNION KIB 0`. Los 31 intervalos de 10 MiB carecían de descriptor en el mapa EFI de este arranque. Al proyectar su incorporación y conservar los demás huecos y reservas, ninguna ubicación alineada a 16 MiB para una CMA contigua de 400 MiB alcanzó esas páginas.

En esa misma pantalla se leyeron 870 336 KiB de RAM EFI baja, 2 619 588 KiB de RAM EFI alta y 409 600 KiB reservados en el intervalo histórico de SSMR. La suma EFI de propósito general fue 3 489 924 KiB. Linux registró **3 307 056 KiB** en `MemTotal`, incluidos 65 536 KiB de CMA. La sonda solo leyó metadatos.

Al cotejar los 31 intervalos en el PC, los 317 440 KiB quedaron íntegramente dentro del primer banco, los bloques libres de LK y la RAM ordinaria de la captura anterior de Android. Queda pendiente identificar al propietario efectivo de esas páginas antes de la entrega EFI en el mismo arranque que vaya a habilitarlas.

Para esta medición se reutilizó la imagen de recovery de la prueba anterior tras verificar su hash y los 91 archivos de su manifiesto de compilación. Fastboot confirmó la restauración del recovery original. Android completó el arranque con 83 % de batería. Se retiraron los dos archivos del diagnóstico después de comprobar sus hashes y se verificó el hash del cargador que ya estaba en la microSD.

### Barrido aislado de las 31 franjas

El diagnóstico `RAM TAILS` comprueba las páginas antes de arrancar un sistema operativo. En el FDT del CPH2205, SSMR solicita un área dinámica mediante `size`, sin una dirección fija en `reg`. El [apartado 3.5.4 de DTSpec](https://devicetree-specification.readthedocs.io/en/latest/chapter3-devicenodes.html#reserved-memory-and-uefi) sitúa la asignación dinámica después de la salida de los servicios de arranque. En Android, el [controlador de OPPO](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/0e1e01b9fb281b02d1f50f12ea475d881f3fafd5/drivers/misc/mediatek/trusted_mem/ssmr/memory_ssmr.c#L367-L394) consulta el área asignada por Linux. El barrido termina en BDS, sin arrancar ese controlador. SEC conserva los 400 MiB históricos como recurso reservado y excluye esa región de la MMU y del barrido.

1. SEC coteja el FDT del arranque con las tablas de LK. Exige los dos bancos conocidos, el perfil de las seis solicitudes dinámicas, un único nodo propietario del identificador de SSMR, los cinco intervalos históricos libres y la coincidencia entre el búfer de logo de LK y la posición histórica de ADSP. Descuenta las páginas protegidas, incluida cualquier intersección parcial con TEE o LCA.
2. Cada bit de una máscara de 31 bits representa la cobertura íntegra de una franja. SEC exige `0x7fffffff` y descarta toda posición que pudiera utilizar cualquiera de las cinco solicitudes bajas. Una sola página ausente cancela el plan entero antes de crear los mapeos adicionales.
3. DXE exige exactamente las 31 bases y longitudes ordenadas. Solicita las páginas convencionales, contrasta HOB, GCD, tipo EFI, traducción de escritura y caché. Escribe y relee dos patrones por dirección, con limpieza e invalidación de caché. Al liberar las páginas vuelve a comprobar su tipo. Los KiB verificados y los ocupados deben sumar 317 440, con cero KiB altos.

**PC y simulación, 14 de diciembre de 2026.** Al procesar el FDT histórico del CPH2205 en PC y en AArch64 emulado, el plan cubrió las 31 franjas en el bloque libre de LK `[0x80000000, 0xbff00000)`. Los ensayos sintéticos rechazaron, entre otros casos, una reserva de un byte, una página ausente en el área histórica de SSMR y un segundo nodo con el mismo identificador. El perfil del SO conservó sus siete intervalos. Se compiló e inspeccionó el firmware ARM64 para la placa.

| RAM de QEMU con AAVMF | Plan (KiB) | Verificados bajos (KiB) | Verificados altos (KiB) | Ocupados (KiB) |
| --- | ---: | ---: | ---: | ---: |
| 6 144 MiB | 317 440 | 317 436 | 0 | 4 |
| 6 208 MiB | 317 440 | 317 436 | 0 | 4 |

Ambas ejecuciones conservaron una página testigo ocupada en la franja 17 y otra inmediatamente antes de su inicio. El verificador rechazó planes incompletos y desplazados. El ensayo confía en que LK y el FDT declaren los propietarios del hardware. Una ampliación del perfil del SO requiere validar por separado sus reservas y medir el mapa EFI final y `MemTotal` en ese mismo arranque. [Reproducción en PC](BUILD.md#barrido-aislado-de-310-mib-del-primer-banco)

**CPH2205, 14 de diciembre de 2026.** La fotografía de `RAM TAILS` muestra 317 440 KiB previstos, 4 376 KiB ocupados, **313 064 KiB verificados en RAM baja** y 0 KiB en RAM alta. El código incrementa estos contadores al terminar la segunda lectura de cada tramo. Se comprobaron 78 266 páginas de 4 KiB. Las 1 094 páginas ocupadas quedaron fuera del barrido. El recorte de la cámara frontal tapa el estado final y el registro visible conserva la línea del plan. No se ve un error de liberación, pero tampoco se lee directamente `PASS`. El siguiente ensayo repitió la verificación y mostró el estado final fuera del recorte.

Los tres barridos sobre intervalos distintos acumulan **3 722 404 KiB (3,550 GiB)** con dos patrones comprobados. La referencia de Linux anterior a la ampliación era de 3 307 056 KiB. El perfil aislado arrancó con 82 % de batería, sin usar la microSD. Fastboot confirmó la escritura del recovery original verificado por SHA-256 y ADB confirmó el arranque completo de Android con 83 %.

### Entrega de las 31 franjas a Linux

El perfil opcional `sd-linux-tail-lab` conserva los siete intervalos de control y añade 31 franjas de 10 MiB. SEC vuelve a comprobar la propiedad con LK, el FDT y las exclusiones del arranque actual. Con la captura del CPH2205, el plan de PC y QEMU AArch64 suma 3 735 520 KiB adicionales al área inicial, repartidos en 38 intervalos. Sólo las 31 franjas entran en el HOB de la prueba de escritura.

BDS exige dos pasadas completas sobre los 317 440 KiB, cero páginas ocupadas y la devolución de todas las asignaciones a memoria convencional. El texto se ha desplazado por debajo de la cámara. Si falta una página o falla la liberación, el barrido termina sin iniciar la microSD. Antes de iniciar la imagen de Linux, BDS valida los descriptores EFI tras cargarla. Cada franja debe quedar cubierta por RAM útil, los prefijos de 6 MiB deben seguir ausentes o reservados y los 400 MiB históricos de SSMR deben figurar como reservados. El kernel obtiene su propio mapa final al salir de los servicios de arranque.

El diagnóstico sólo se ha diseñado para el kernel de laboratorio con ACPI y un initramfs mínimo. PID 1 comprueba el perfil y la ausencia de las rutas de SSMR y `trusted_mem` en sysfs. La pantalla `LINUX TAILS MEASURED` informa de una medición. Se buscan 317 440 KiB en `TAIL EFI`, 409 600 KiB en `SSMR RESERVED` y 0 KiB en `CMA REACH UNION`. El último valor comprueba la geometría para una posible ubicación contigua de 400 MiB con la alineación estudiada. La ganancia se calcula restando 3 307 056 KiB al nuevo `MemTotal`. CMA ya está incluida en ese total.

**Simulación en QEMU ARM64, 7 168 MiB.** Los tres casos arrancaron Linux y reiniciaron la máquina virtual. En todos se midieron 409 600 KiB reservados en el intervalo histórico y 65 536 KiB de CMA. Un cuarto arranque comprobó el perfil anterior. [Reproducción en PC](BUILD.md#medición-de-las-31-franjas-en-linux)

| Configuración virtual | Franjas útiles, KiB | Alcance de CMA, KiB | Total EFI, KiB | MemTotal, KiB |
| --- | ---: | ---: | ---: | ---: |
| Prefijos excluidos | 317 440 | 0 | 6 919 720 | 6 677 688 |
| Prefijos y primera franja excluidos | 307 200 | 0 | 6 909 480 | 6 667 468 |
| Sin excluir los prefijos | 317 440 | 317 440 | 6 921 708 | 6 679 680 |

**CPH2205, 14 de diciembre de 2026.** La primera foto muestra `RAM TAILS PASS`, 317 440 KiB previstos, 317 440 KiB verificados en RAM baja, 0 KiB altos y 0 KiB ocupados en las franjas. Quedó confirmada la liberación de las 79 360 páginas. En la misma foto se ve la instalación de ACPI, la lectura de `EFI/OPPO/TAILS/LINUX.EFI` desde la microSD a cuatro bits y 13 MHz y el paso por `ReadyToBoot`. La segunda foto muestra `LINUX TAILS MEASURED`.

| Medición física, KiB | Control | Con 31 franjas | Cambio |
| --- | ---: | ---: | ---: |
| EFI por debajo de 4 GiB | 870 336 | 1 187 776 | +317 440 |
| EFI desde 4 GiB | 2 619 588 | 2 619 588 | 0 |
| EFI total de propósito general | 3 489 924 | 3 807 364 | +317 440 |
| **Linux MemTotal** | **3 307 056** | **3 617 740** | **+310 684** |
| Linux CmaTotal | 65 536 | 65 536 | 0 |
| Reserva EFI de SSMR | 409 600 | 409 600 | 0 |
| Alcance calculado de la CMA sobre las franjas | 0 | 0 | 0 |

Linux contó **317 440 KiB en `TAIL EFI`**. La diferencia entre el total EFI y `MemTotal` pasó de 182 868 a 189 624 KiB. Quedan 6 756 KiB del incremento de EFI sin reflejar en el aumento neto de Linux. Estas mediciones por sí solas no permiten atribuirlos a un componente concreto. El teléfono alcanzó **3,450 GiB utilizables**, frente a los 5,480 GiB de referencia. Los tres barridos de regiones distintas, tomando la verificación completa más reciente de las franjas una sola vez, suman 3 726 780 KiB comprobados con dos patrones en ejecuciones distintas.

Se verificaron los hashes de los dos archivos temporales de la microSD. La prueba y la restauración comenzaron con 85 % de batería. Fastboot confirmó la escritura del recovery original cuyo SHA-256 se cotejó con el respaldo. ADB confirmó el arranque completo de Android con 85 %. Tras comprobar sus hashes se retiraron ambos archivos y se verificó que el cargador EFI previo seguía intacto. Esta medición corresponde al Linux de diagnóstico con una CPU y ACPI. La entrega a otros sistemas requiere validar su política de reservas.

### Inventario de SSPM y perfil de recovery

**CPH2205, 14 de diciembre de 2026.** La [sonda de inventario de SEC](https://github.com/h0nda1337/oppo-reno5-lite-cph2205-edk2-uefi/commit/bbac7c2c531a7dc8ff516c6084aafe54a071fe1a) se ejecutó en EL1 con cero intervalos adicionales en uso. La foto del teléfono confirma las coincidencias siguientes con la captura procesada en PC y QEMU de espacio de usuario AArch64.

| Lectura de SEC | Resultado físico |
| --- | --- |
| `LK MEMORY INVENTORY` | SUCCESS, 2 bancos, 6 GiB, 14 bloques libres, 23 propietarios y 6 solicitudes dinámicas |
| `LK LINUX COMPARISON` | SUCCESS, 5 de 5 intervalos libres, coincidencia del logo con ADSP |
| `LK TAIL MASK` | `0x7fffffff`, 317 440 KiB libres |
| `LK CANDIDATE` | 2 640 592 KiB bajos y 2 621 712 KiB altos |
| `LK SSPM PROFILE` | SUCCESS |
| `LK SSPM BAND` | 524 288 KiB, de los que el grupo inicial ocupa 143 304 KiB y el completo 322 372 KiB |

La pantalla llegó a `LK END INVENTORY`. Los conjuntos se solapan y no se suman. El perfil de inventario termina en SEC, sin barrido ni arranque de Linux. La [medición física de 3 617 740 KiB](https://github.com/h0nda1337/oppo-reno5-lite-cph2205-edk2-uefi/commit/d5c394564daa026ed7e99f49a885de9abd00a977) sigue siendo la referencia de RAM utilizable por el sistema arrancado mediante EDK2.

**Por qué importa el modo de arranque.** En un registro de Android con módem, CCCI indica el inicio de MD1 en `0xac000000` y la ubicación de sus argumentos en `0xbff60000`. Ambos afectan a regiones estudiadas. En registros de recovery, LK indica que omite la carga del módem. El FDT capturado en recovery contiene el modo 2, la etiqueta `atag,mdinfo` con datos nulos y dos copias de 48 bytes a cero de `ccci,modem_info_v2`. El plan de los cinco intervalos pequeños, el de las 31 franjas y sus combinaciones con Linux exigen ahora esa firma en el FDT de ese arranque. Rechazan también una etiqueta antigua de módem o un nodo `chosen@0` alternativo. Se mantienen las comprobaciones de cobertura libre y propietarios de LK. [Modos de arranque de MediaTek](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/drivers/misc/mediatek/include/mt-plat/mtk_boot_common.h#L10-L17) · [Lectura de la información del módem](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/drivers/misc/mediatek/ccci_util/ccci_util_lib_fo.c#L896-L920)

**Dos áreas distintas de SSPM.** El registro del preloader indica que inicia el coprocesador antes de LK. La entrada de propietario `SSPM-reserved` en LK y el nodo fijo `no-map` del FDT coinciden en el intervalo de 1 MiB `[0x7fac0000, 0x7fbc0000)`. Por separado, `reserve-memory-sspm_share` solicita 5 184 KiB alineados a 64 KiB sin fijar una dirección. El recurso de Linux deja un hueco del mismo tamaño en `[0x9faf0000, 0xa0000000)`. La reconstrucción histórica atribuye ese hueco a la región compartida. El controlador de Android obtiene el área asignada y comunica un subintervalo al coprocesador por IPI. Se conservan ambas exclusiones. [Asignación compartida en el kernel de OPPO](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/drivers/misc/mediatek/sspm/sspm_reservedmem.c#L50-L86) · [Inicialización del servicio](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/drivers/misc/mediatek/sspm/sspm_plt.c#L130-L158)

**Proyección sobre la captura.** LK muestra libres 512 MiB en `[0x80000000, 0xa0000000)`. Dentro de esta zona se dejan fuera los primeros 6 MiB de cada bloque de 16 MiB y el hueco histórico de SSPM. En cada uno de los primeros 31 bloques se retira además una página de 4 KiB, a 5 MiB del inicio de la franja restante. Los segmentos de 5 120 KiB y 5 116 KiB son más cortos que la solicitud de SSPM. El tramo final de 5 056 KiB ya cumple esa condición.

| Proyección de PC | Intervalos | Páginas de separación | KiB candidatos | KiB alcanzables por SSPM si se reponen las separaciones |
| --- | ---: | ---: | ---: | ---: |
| Grupo inicial, bloques 17 a 30 desde el bloque 0 | 28 | 14 | 143 304 | 143 304 |
| Conjunto completo, incluido el grupo inicial | 63 | 31 | 322 372 | 317 316 |

El modelo sólo incluye los intervalos indicados dentro de los 512 MiB. Fuera de esa zona acepta toda la DRAM excepto las exclusiones fijas `no-map` y los 400 MiB de SSMR. Con las separaciones, ninguna de las seis solicitudes cabe en una posición que toque las páginas candidatas. El ensayo negativo repone cada página por separado y comprueba que SSPM vuelve a alcanzar la franja afectada.

**Límite de la evidencia.** La sonda exige el perfil de recovery, la reserva fija de SSPM sin mapeo, las seis solicitudes conocidas y la cobertura de la zona completa tras las exclusiones. El código sólo cuenta los intervalos. No los lee, no los escribe y no crea descriptores para ellos. La geometría limita futuras asignaciones del SO. Por sí sola no descarta que el coprocesador ya activo esté usando memoria. [Reproducción en PC](BUILD.md#inventario-de-sspm-y-módem-en-sec)

**Regreso a Android.** La prueba comenzó con 95 % de batería y utilizó únicamente la partición recovery. Al regresar a Android se comprobó el hash del respaldo original, Fastboot confirmó la escritura de la copia y ADB verificó el arranque normal de Android con 95 %. No se hizo una lectura independiente de la partición tras escribirla. La prueba no necesitó archivos en la microSD.

### Exclusiones de SSPM y SSMR

**Evidencia histórica del teléfono.** El [verificador de registros del preloader](../scripts/inspect_sspm_boot.py) encontró ocho secuencias completas hasta LK, siete con la etiqueta de arranque normal y una con la de arranque anómalo. Se descartó un saludo de LK aislado. El archivo puede contener copias de un mismo arranque. En las ocho secuencias el preloader reservó 1 MiB fijo, inició SSPM y después enumeró un bloque libre de 1 047 552 KiB en `[0x80000000, 0xbff00000)`. El analizador coteja los dos bancos completos. Tolera líneas de asignación genéricas truncadas anteriores a la reserva y exige límites legibles a partir de ella. El registro describe las asignaciones del preloader. No permite determinar qué direcciones consultaba SSPM por su cuenta.

**Control V2 de las 31 franjas.** El perfil `sd-linux-tail-lab` ahora exige en SEC el mismo inventario de SSPM de la sonda y la reserva fija sin mapeo. Antes de escribir patrones, BDS comprueba la lista de HOB, el mapa global de direcciones de DXE (GCD), los descriptores EFI y la traducción de cada dirección de identidad. Las tres regiones deben cumplir estas condiciones.

| Región | HOB de recurso | GCD | Mapa EFI |
| --- | --- | --- | --- |
| SSPM fijo, 1 MiB | Una reserva exacta | Reservado | Reservado sin atributo runtime |
| Banda baja, 512 MiB | Ausente | Inexistente | Sin descriptor de ningún tipo |
| SSMR alto, 400 MiB | Una reserva exacta | Reservado | Reservado sin atributo runtime |

Ninguna región admite un HOB de asignación ni el atributo runtime activo en GCD. Para las 233 728 páginas, BDS solicita traducciones con `AT` sin leer el contenido de las direcciones excluidas. Sólo acepta fallos de traducción de primera etapa en los niveles 0 a 3, según los [campos de PAR_EL1](https://www.df.lth.se/~getz/ARM/SysReg/AArch64-par_el1.html). Un fallo de permisos detiene el ensayo. Esta consulta comprueba las direcciones de identidad de la CPU en ese instante. Quedan fuera de su alcance otros alias virtuales, los accesos de otros dispositivos y las tablas posteriores del SO.

El perfil vuelve a comprobar el mapa EFI antes de `LoadImage` y después de la carga, antes de `StartImage`. Si ese segundo control falla, BDS solicita descargar el ejecutable sin iniciarlo. Linux reconstruye el mapa final a partir de `efi=debug`. En la nueva pantalla de doce líneas, `SSPM FIXED` cuenta los KiB reservados sin atributo runtime dentro del MiB fijo. `SSPM BAND` cuenta **todos** los KiB con descriptor en los 512 MiB, incluso los reservados. En el teléfono se esperan respectivamente **1 024 y 0 KiB**. La [medición física anterior](#entrega-de-las-31-franjas-a-linux) precede a estos controles.

**Comprobaciones en PC y QEMU.** Se probaron HOB y mapas sintéticos, incluidos solapamientos de un byte, cambios de tipo, huecos de una página y reservas marcadas para runtime. En x64 y en QEMU de espacio de usuario ARM64 se recorrieron las 233 728 páginas simuladas y se comprobaron las 1 024 combinaciones de los diez bits bajos del resultado de traducción. En dos máquinas AAVMF, la instrucción `AT` distinguió dos páginas de RAM asignadas de una dirección sin traducción a 8 GiB. La geometría completa del teléfono se probó con datos sintéticos. [Cómo reproducirlo](BUILD.md#simulación-de-la-zona-de-sspm)

### Cuenta de RAM en el CPH2205

**Prueba física del 14 de diciembre de 2026.** Con la [revisión 772ae29](https://github.com/h0nda1337/oppo-reno5-lite-cph2205-edk2-uefi/commit/772ae29ba39f3e91d9df7aaafc6d6d9012873a05), la primera foto muestra `RAM TAILS PASS`, 317 440 KiB bajos verificados y cero KiB ocupados. La segunda muestra los [doce renglones de Linux](../evidence/linux-ram-accounting-cph2205-2026-12-14.txt). El mapa de 31 franjas se mantuvo igual que en la [primera medición](#entrega-de-las-31-franjas-a-linux).

| Lectura (KiB) | Primera medición | Control V2 | Cambio |
| --- | ---: | ---: | ---: |
| EFI por debajo de 4 GiB | 1 187 776 | 1 187 776 | 0 |
| EFI desde 4 GiB | 2 619 588 | 2 619 588 | 0 |
| EFI general | 3 807 364 | 3 807 364 | 0 |
| Linux `MemTotal` | 3 617 740 | 3 617 740 | 0 |

Linux contó 3 946 908 KiB presentes, incluidas reservas. Restar los 332 632 KiB de reserva inicial y sumar 328 KiB liberados del initramfs y 3 136 KiB de inicialización da **3 617 740 KiB**, exactamente el valor de `MemTotal`. El excedente de páginas presentes sobre el total EFI fue de 139 544 KiB. Por tanto, la diferencia de EFI a Linux fue 332 632 − 328 − 3 136 − 139 544 = **189 624 KiB**. Esta igualdad explica el total sin atribuir cada página a un propietario. Los 65 536 KiB de CMA y los 65 536 KiB de SWIOTLB ya intervienen en los contadores y no se vuelven a sumar ni descontar.

Las 31 franjas aportaron 317 440 KiB. El alcance calculado de CMA fue cero. Se conservaron los 409 600 KiB reservados de SSMR y los 1 024 KiB fijos de SSPM. Los contadores `BAND`, `PREFIX` y `SPLIT` dieron cero. La observación se limita al mapa entregado a esta versión de Linux. Sigue sin demostrar si otros dispositivos acceden a los intervalos excluidos. [Reproducir el cálculo](BUILD.md#contadores-de-linux-y-ampliación-virtual-de-las-franjas)

**Restauración.** El teléfono inició y terminó con 98 % de batería. Tras volver a Android se verificó el SHA-256 del respaldo original. Fastboot confirmó su escritura en recovery y ADB confirmó el arranque de ColorOS. Se comprobaron los dos archivos temporales antes de retirarlos y el hash del cargador previo de la microSD coincidió. No se releyó la partición tras la escritura.

### Inventario de conectividad y coprocesadores

**Análisis en PC con capturas anteriores del CPH2205.** El [comparador de ADSP y SCP](../scripts/inspect_dsp_memory.py) identificó dos secuencias completas de recovery y una interrumpida antes de la entrega al kernel por un error de descompresión. El registro puede repetir secuencias. En las completas, LK indicó que deshabilitó SCP, omitió la carga del módem y de ADSP y devolvió el búfer del logotipo. En el FDT de recovery, los dos coprocesadores tienen `status` de ocho bytes con el valor `disabled`, sin terminador. Persisten las dos solicitudes dinámicas `no-map`.

De las 720 permutaciones de las seis solicitudes se obtuvieron dos distribuciones. Sólo una coincide con el árbol de recursos histórico de Linux. En ella ADSP ocupa los 16 MiB del búfer inicial del logotipo, en `[0x7e800000, 0x7f800000)`. Un registro independiente del controlador SCP confirma los 3 584 KiB en `[0x8f000000, 0x8f380000)`. Las capturas proceden de momentos distintos. Esta reconstrucción no acredita que las reservas estén libres para otro sistema.

El [comparador de conectividad](../scripts/inspect_connectivity_memory.py) resolvió las referencias `memory-region` a sus proveedores y encontró un consumidor por reserva en el FDT. El modelo aparta los primeros 6 MiB de los bloques que comienzan en `0xbe000000` y `0xbf000000` para cubrir ambos órdenes históricos. En los 30 bloques anteriores se estudia qué partes de los prefijos propuestos podría alcanzar cada solicitud alineada a 16 MiB.

| Alcance potencial sobre los prefijos en KiB | Wi-Fi | consys |
| --- | ---: | ---: |
| Antes de excluir los primeros 64 KiB de cada bloque | 182 400 | 120 960 |
| Con las 30 exclusiones | 0 | 0 |
| Al retirar una sola exclusión, en cada uno de los 30 ensayos | 6 080 | 4 032 |

Los dos conjuntos se solapan. Cada cifra es la unión de ubicaciones posibles para una solicitud. El cálculo supone que las exclusiones se respetan y sólo modela estas dos solicitudes. Sigue pendiente descartar otros accesos, incluido DMA autónomo.

**Inventario nativo probado en PC.** En el FDT archivado, `OppoReviewLkConsumers` contó 514 048 KiB libres según LK tras las exclusiones fijas en `[0xa0000000, 0xbf600000)`. El total comprende 317 440 KiB de las 31 franjas conocidas, 182 400 KiB de prefijos propuestos, 1 920 KiB de separación y los 12 288 KiB apartados para ambos órdenes históricos. La comprobación exige también el intervalo del logotipo y los 3 584 KiB correspondientes a SCP fuera de esa banda. Valida los enlaces esperados y la unicidad de los proveedores. La búsqueda de otros consumidores por referencia se realiza en PC.

Las pruebas cubrieron 19 exclusiones de un byte, incluidos ambos extremos de los dos intervalos altos, y 42 cambios de propiedades. Se usaron un FDT sintético y la captura privada. En x86-64 con ASan y UBSan y en AArch64 con QEMU de usuario, el inventario rechazó las alteraciones y conservó la salida anterior. El perfil de inventario aislado sólo lee las tablas y termina en SEC. [Pasos de reproducción](BUILD.md#comprobación-de-conectividad-y-coprocesadores) El perfil `sd-linux-high-lab` incorporó después esa comprobación antes de iniciar DXE y alcanzó el [barrido en el teléfono](#barrido-alto-en-el-cph2205).

**Separación de perfiles antes del ensayo de 96 MiB.** La compilación inicial sólo incorporó la nueva comprobación en `lk-memory-probe`. El análisis estático estimó un uso máximo de la pila inicial de SEC de 11 664 de 16 384 bytes en ese perfil y 11 856 en `sd-linux-tail-lab`. Los 8 MiB del FD de Linux recompilado coincidieron byte por byte con el FD del [control físico](#cuenta-de-ram-en-el-cph2205). Su SHA-256 es `ca7cf49e5aa6035346ff8f11760c0bd7eb0166da556d04b954fcbd7b634a6349`.

### Los 96 MiB anteriores a SSMR

**Datos históricos del CPH2205.** En la primera captura de recovery, Linux registró una sola reserva de 496 MiB en `[0x1a0000000, 0x1bf000000)`. El registro del controlador situó los 400 MiB de SSMR en `[0x1a6000000, 0x1bf000000)`. El [ensayo posterior](#reservas-del-kernel-de-recovery-en-el-cph2205) identificó los primeros 96 MiB. Al recorrer el FDT guardado, el inventario de SEC encuentra cobertura libre según LK en ambos intervalos tras descontar las exclusiones fijas. LK describe un momento anterior al uso de memoria por Linux. La línea `LK HIGH GAP=98304 SSMR=409600 KiB` cuenta la cobertura de los dos intervalos sin acceder a sus páginas.

**Hipótesis de metadatos del kernel.** Con Clang 19.1.7, el [ensayo de cabeceras](../scripts/check_arm64_page_layout.py) compiló un objeto AArch64 para medir los tipos del [kernel de referencia de OPPO](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/include/linux/mm_types.h) con la configuración guardada del recovery del CPH2205. Se midieron 64 bytes por `struct page`, alineación de 16 bytes, páginas de 4 KiB, secciones de 1 GiB y bloques de 2 MiB. La compilación parcial usa las cabeceras de la versión pública 4.19.191. No genera un kernel completo ni certifica la identidad del binario instalado.

Con un solo nodo y `SPARSEMEM_VMEMMAP`, los fragmentos de RAM del árbol de recursos tocan seis [secciones de 1 GiB](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/arch/arm64/include/asm/sparsemem.h#L19-L22). Cada sección requiere 262 144 estructuras de 64 bytes, que ocupan 16 MiB tras el redondeo a bloques de 2 MiB. El [asignador de memoria dispersa](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/mm/sparse.c#L346-L443) intenta obtener un bloque para todo el nodo.

El [modelo](../scripts/inspect_lk_memory.py) deduce la dirección antes de compararla con la reserva sin nombre. Usa el conjunto de páginas altas de LK que coincide con la RAM de Linux tras descontar las exclusiones fijas y la asignación conocida de SSMR. Con una [búsqueda descendente](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/mm/memblock.c#L225-L244), los menos de 16 MiB que quedan sobre SSMR no admiten el bloque de 96 MiB. El primer espacio suficiente es exactamente `[0x1a0000000, 0x1a6000000)`. La coincidencia depende del tamaño de la estructura y del orden de asignación. La traza posterior identifica el uso por Linux. La actividad de firmware o periféricos requiere una comprobación independiente. El plan de Linux para el teléfono mantiene excluidos los 496 MiB.

**Simulación en QEMU ARM64 y AAVMF.** Se mantuvieron fijos los 400 MiB de SSMR, las 31 franjas, la reserva de SSPM y sus 512 MiB de banda baja. En seis arranques de Linux 6.12.117, el ensayo varió únicamente la parte expuesta de los 96 MiB. La aplicación EFI comprobó cada límite antes de iniciar Linux. El initramfs midió por separado la RAM general (`GAP`) y las páginas reservadas sin atributo de runtime (`HELD`) dentro de la franja.

| RAM virtual (MiB) | GAP (KiB) | HELD (KiB) | EFI alta (KiB) | Total EFI (KiB) | Reserva inicial (KiB) | MemTotal (KiB) | Aumento (KiB) |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 6 400 | 0 | 98 304 | 2 891 240 | 5 315 048 | 1 468 624 | 5 088 440 | 0 |
| 6 400 | 49 152 | 49 152 | 2 940 392 | 5 364 200 | 1 419 568 | 5 137 496 | 49 056 |
| 6 400 | 98 304 | 0 | 2 989 544 | 5 413 352 | 1 370 512 | 5 186 552 | 98 112 |
| 7 168 | 0 | 98 304 | 3 677 672 | 6 101 480 | 1 482 448 | 5 861 048 | 0 |
| 7 168 | 49 152 | 49 152 | 3 726 824 | 6 150 632 | 1 433 392 | 5 910 104 | 49 056 |
| 7 168 | 98 304 | 0 | 3 775 976 | 6 199 784 | 1 384 336 | 5 959 160 | 98 112 |

En los seis casos, la RAM baja de EFI se mantuvo en 2 423 808 KiB y la cuenta de Linux cerró con residuo cero. Al exponer toda la franja, la diferencia entre el aumento de EFI y el de Linux fue de 192 KiB. Los mapas de QEMU tienen descriptores para toda la zona. En el perfil físico anterior, el espacio de 96 MiB queda fuera del plan. **El incremento simulado no se suma al resultado del OPPO.** [Reproducir la prueba](BUILD.md#intervalo-alto-anterior-a-ssmr) · [Contadores y SHA-256 de las seis ejecuciones de QEMU](../evidence/linux-ram-high-gap-qemu-2026-12-14.json)

### Segundo banco medido en el CPH2205

El 15 de diciembre de 2026 el CPH2205 arrancó el perfil `sd-linux-rank-lab` desde recovery con EDK2 nativo y Linux ARM64 desde la microSD. La [pantalla del firmware](../evidence/linux-rank-cph2205-2026-12-15.json) mostró `RAM RANK PASS`. Se comprobaron 579 584 KiB bajos y 98 304 KiB altos con 0 KiB ocupados. El total de **662 MiB** incluye las 31 franjas de control, el bloque del segundo banco y los 96 MiB altos. ACPI se publicó y se leyó de vuelta con el RSDP en `0x19f719000`. La microSD alcanzó `ReadyToBoot` y Linux mostró los [doce renglones del informe](../evidence/linux-rank-cph2205-2026-12-15.txt).

| Medida en KiB | Control de 96 MiB | Con el segundo banco | Cambio |
| --- | ---: | ---: | ---: |
| EFI general bajo 4 GiB | 1 187 776 | 1 449 920 | +262 144 |
| EFI general desde 4 GiB | 2 717 892 | 2 717 892 | 0 |
| EFI general total | 3 905 668 | 4 167 812 | +262 144 |
| RAM presente en Linux | 4 045 212 | 4 307 356 | +262 144 |
| Reserva inicial | 334 872 | 339 484 | +4 612 |
| Liberada tras el inicio | 3 464 | 3 468 | +4 |
| **Linux `MemTotal`** | **3 713 804** | **3 971 340** | **+257 536** |

La cuenta `4 307 356 − 339 484 + 332 + 3 136 = 3 971 340 KiB` cierra sin residuo. Los **256 MiB** del intervalo `[0xc0000000, 0xd0000000)` figuran como RAM general, sin páginas retenidas. La reserva neta creció 4,5 MiB, así que Linux ganó **251,5 MiB**, 4 MiB menos que en QEMU. La pantalla permite cuantificar esa diferencia. Para repartirla entre componentes se necesita el detalle de las asignaciones del kernel.

**Dos páginas altas identificadas.** En este arranque, `GAP 98296` y `X 8 N 1` cubren los 98 304 KiB. El único descriptor adicional es de tipo 9 (`EfiACPIReclaimMemory`), con atributos `0x9`. El contador de RAM general de EFI lo excluye. Esta clasificación explica el mismo desfase numérico que se observó en el control. La pantalla anterior no incluía el tipo y tampoco se deduce de la nueva qué objeto ocupa esas dos páginas. El RSDP está fuera del intervalo.

El valor de `SSMR` se mantuvo en 409 600 KiB y `F` en 1 024 KiB. `B`, `P`, `S` y `REACH` marcaron cero. CMA y SWIOTLB conservaron 65 536 KiB cada uno. La prueba arranca Linux con `maxcpus=1` y conserva las exclusiones de la placa. La validación se limita a este arranque.

**Restauración.** La batería marcó 100 % al inicio y al final. Fastboot confirmó la escritura de la copia original de recovery verificada por SHA-256. ADB confirmó el arranque de ColorOS F.72. Se comprobó el contenido de los dos archivos temporales antes de retirarlos, la ausencia de la carpeta de prueba y la huella del cargador previo de la microSD. No se releyó la partición recovery.

### Memoria del módem en dos modos de arranque

**24 de diciembre de 2026, análisis de registros anteriores.** Dos arranques fallidos de Android, modo 0, coinciden en la descripción de MD1 que entregó LK y en las devoluciones registradas por Linux. Un registro distinto de recovery, modo 2, muestra que LK omitió la carga del módem. En ese arranque el kernel informó base, tamaño y número de etiquetas en cero y ninguna imagen habilitada. Se cotejaron también las propiedades vacías en dos FDT de recovery y ocho mensajes del kernel de fábrica. [Cifras agregadas](../evidence/modem-memory-2026-12-24.json) y [pruebas](BUILD.md#comparación-de-la-memoria-del-módem-entre-modos).

En cada intento de Android, MD1 tenía **248 MiB** declarados en `[0xac000000, 0xbb800000)`. Para cada devolución se comprobaron las direcciones físicas del procesador, los desplazamientos relativos al módem, la cantidad liberada en páginas y el resultado. El [lector de CCCI](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/drivers/misc/mediatek/ccci_util/ccci_util_lib_fo.c#L930-L976) y el [código de AMMS](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/drivers/misc/mediatek/memory-amms/memory-amms.c#L126-L154) explican por qué hace falta el mensaje de liberación además del código de retorno.

| Intervalos de los registros, KiB | Total | Coinciden con las 31 franjas de SLOT | Otros de SLOT | Prefijos | Guardas de 64 KiB | Banda de 2 a 2,5 GiB |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Devoluciones dentro de MD1 | 129 152 | 78 272 | 0 | 50 432 | 448 | 0 |
| MD1 sin devolución registrada | 124 800 | 77 376 | 0 | 46 848 | 576 | 0 |
| Quinta devolución, contigua a MD1 | 8 192 | 8 192 | 0 | 0 | 0 | 0 |
| Memoria compartida | 36 864 | 0 | 0 | 0 | 0 | 36 864 |
| Mapeo de etiquetas de LK | 64 | 0 | 64 | 0 | 0 | 0 |

Las primeras dos filas completan los 253 952 KiB declarados. La quinta devolución empieza exactamente en el extremo superior de MD1 y termina en `0xbc000000`. Las cinco suman 137 344 KiB. La memoria compartida consta de 9 MiB y 27 MiB. Los 22 MiB de CCB están **dentro** del segundo intervalo. El controlador confirmó ambas regiones al inicializarse. Las 22 etiquetas de LK ocupaban 2 872 bytes de un mapeo de 64 KiB. Se contabiliza la extensión mapeada, sin presuponer su permanencia tras [la limpieza de CCCI](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/drivers/misc/mediatek/ccci_util/ccci_util_lib_fo.c#L1027-L1041).

**Límite de uso.** Los 77 376 KiB de coincidencia con MD1 sin devolución registrada explican por qué el plan de recovery no se puede trasladar a un arranque normal. El registro de recovery con cabecera vacía tampoco demuestra aislamiento de DMA. No se deduce la ubicación de los 94 400 KiB de diferencia entre recovery y [ColorOS](#zonas-de-coloros-en-el-cph2205). Se mantienen las restricciones de radio, SSPM y SSMR.

**Pruebas en PC.** Con una copia del FDT sintético completo y otra del FDT archivado se cambió por separado cada byte de `ccci,modem_info_v2` en `/chosen` y `/mddriver`. Se ensayaron además la base, el tamaño y el número de etiquetas [en sus posiciones del formato v2](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/drivers/misc/mediatek/ccci_util/ccci_util_lib_fo.c#L63-L70) en una, otra o ambas propiedades. SLOT rechazó los 99 casos y conservó las salidas sin modificar, tanto en la prueba local como en ARM64 emulado. Con las propiedades restauradas volvió a generar el plan original.

### Ampliación con el módem y la conectividad aislados

El perfil experimental `sd-linux-prefix-lab` toma como control el [segundo banco medido en el teléfono](#segundo-banco-medido-en-el-cph2205). En los primeros 30 bloques de 16 MiB a partir de `0xa0000000` añade el intervalo entre los desplazamientos de 64 KiB y 6 MiB. Los 30 tramos miden 6 080 KiB cada uno. El plan excluye 30 separaciones de 64 KiB y los primeros 6 MiB de `0xbe000000` y `0xbf000000`, un total de **14 208 KiB**. Así conserva las dos distribuciones históricas de Wi-Fi y consys. Mantiene fuera del ensayo los 512 MiB de la banda de SSPM, el MiB fijo y los 400 MiB altos de SSMR.

**Fuentes del CPH2205.** El [análisis de los módulos F.72](../scripts/inspect_connectivity_modules.py) coteja en PC el proveedor de reloj, los dominios y las ventanas de registros en el árbol original y el que entregó LK al recovery. Comprueba el SHA-256 de `vendor.img`, la versión de kernel, el orden de los tres módulos, sus dependencias y las reubicaciones ELF sin cargarlos. Las [referencias encontradas](../evidence/connectivity-modules-2026-12-15.json) enlazan la consulta de reserva de WMT con su inicialización y muestran la solicitud de memoria de Wi-Fi durante `mtk_axi_probe`. En la traza del recovery original no apareció una reserva, retirada ni liberación temprana que tocase los 182 400 KiB nuevos. Estas observaciones se limitan a ese arranque y a los controladores examinados.

Como referencia separada, otro árbol publicado por OPPO contiene las consultas de [WMT](https://github.com/oppo-source/android_kernel_modules_oppo_mt6765/blob/6373cd3367f5b404839a2689c6e88f008469e604/source/vendor/mediatek/kernel_modules/connectivity/common/common_main/platform/mtk_wcn_consys_hw.c#L252-L269), el [adaptador MT6779](https://github.com/oppo-source/android_kernel_modules_oppo_mt6765/blob/6373cd3367f5b404839a2689c6e88f008469e604/source/vendor/mediatek/kernel_modules/connectivity/common/common_main/platform/mt6779.c#L1478-L1489) y el [controlador AXI de Wi-Fi](https://github.com/oppo-source/android_kernel_modules_oppo_mt6765/blob/6373cd3367f5b404839a2689c6e88f008469e604/source/vendor/mediatek/kernel_modules/connectivity/wlan/core/gen4m/os/linux/hif/axi/axi.c#L644-L659). El análisis del dispositivo se apoya en los binarios locales y el FDT. No se presume coincidencia de versión con esas referencias.

**Comprobación en SEC y BDS.** El [código de plataforma MT6779 de OPPO](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/drivers/clk/mediatek/clk-mt6779-pg.c#L5508-L5512) permite contrastar el orden de las ventanas. Se comprueban los [registros de energía](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/drivers/clk/mediatek/clk-mt6779-pg.c#L168-L172), las [solicitudes y confirmaciones de protección del bus](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/drivers/clk/mediatek/clk-mt6779-pg.c#L212-L217), las [máscaras](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/drivers/clk/mediatek/clk-mt6779-pg.c#L255-L291) y los [bits de estado](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/drivers/clk/mediatek/clk-mt6779-pg.c#L519-L522). Se contrastan por separado [MD1](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/drivers/clk/mediatek/clk-mt6779-pg.c#L1048-L1082) y [CONN](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/drivers/clk/mediatek/clk-mt6779-pg.c#L1141-L1200). Las confirmaciones del bus por sí solas son insuficientes para concluir que un dominio está apagado.

[OppoRamIsolation.h](../OppoReno5LitePkg/Include/OppoRamIsolation.h) lee ocho registros de 32 bits de INFRACFG y SPM sin escribirlos. Exige tres lecturas completas idénticas, pantalla activa, MD1 y CONN apagados, y protección solicitada y confirmada en ambos grupos. SEC verifica el perfil de recovery, inventario de LK, proveedores y usuarios de `memory-region` antes de leer. Ante un rechazo de aislamiento en SEC muestra `PREFIX ISOLATION` y `PREFIX BUS` y solicita reinicio a los 60 segundos. Comprueba el aislamiento antes de construir los HOB y después de activar la MMU. Un estado estable durante unas lecturas sólo describe esos instantes.

BDS retiene los 30 tramos adicionales, los 256 MiB de RANK y los 96 MiB altos mediante 32 asignaciones `EfiLoaderData` con nombre. Comprueba propietario, longitud, cobertura, GCD y traducción antes de los patrones. En conjunto con las 31 franjas anteriores barre **761 984 KiB bajos y 98 304 KiB altos**, en total **860 288 KiB**. Repite las lecturas de aislamiento por tramo y por pasada. Antes de liberar la primera de las 32 asignaciones vuelve a comprobar el contenido de todas, después de la instalación de ACPI y la carga de la imagen. Una discrepancia invalida la prueba. El perfil requiere los huecos ausentes en HOB, GCD, MMU y mapa EFI en las etapas que comprueba. El barrido sigue siendo un diagnóstico limitado a un arranque sin controladores de radio.

**PC y simulación.** En el FDT de recovery se obtuvieron 70 recursos adicionales que suman 4 278 368 KiB. El verificador de pila siguió 108 funciones de SEC antes del cambio de pila y acotó el máximo en 13 520 de 16 384 bytes. Dos compilaciones locales produjeron el FD con SHA-256 `0cdbec16285f85ba5c11031fe0d7bc1c1a4cd06521ceff720deb1d83a2a6b702`. En dos máquinas AAVMF de 6 144 y 6 208 MiB se ensayaron los 32 bloqueos simultáneos, inyección de propietario y tamaño erróneos, conflicto con ACPI, alteración de la última palabra, invalidación de la prueba y reasignación exacta. El estado eléctrico del MT6779 se comprueba por separado con entradas sintéticas.

**Linux virtual.** En [doce arranques](../evidence/linux-prefix-qemu-2026-12-15.json) de Linux 6.12.117 se conservaron el mismo kernel, initramfs, AAVMF y aplicación de reserva. Las cuatro configuraciones usan `maxcpus=1`. Las columnas de `MemTotal` están en KiB.

| RAM de la VM en MiB | CPU descritas | Control | 15 tramos | 30 tramos |
| ---: | ---: | ---: | ---: | ---: |
| 6 400 | 2 | 5 186 552 | 5 277 572 | 5 368 592 |
| 6 400 | 8 | 5 185 736 | 5 276 756 | 5 367 776 |
| 7 168 | 2 | 5 959 160 | 6 050 180 | 6 141 200 |
| 7 168 | 8 | 5 958 344 | 6 049 364 | 6 140 384 |

Respecto a cada control, EFI ganó 91 200 o 182 400 KiB bajos y Linux ganó 91 020 o **182 040 KiB**. La parte alta se mantuvo constante y el residuo contable fue cero. El indicador `G` mide la cobertura por descriptores dentro de los 14 208 KiB excluidos. AAVMF conserva descriptores reservados en todos ellos, por lo que muestra `G 14208`. En el CPH2205 se exige `G 0`. Un descriptor de memoria general que invada esas zonas invalida la lectura. [Instrucciones de reproducción](BUILD.md#ensayo-de-30-tramos-con-aislamiento)

### Aislamiento medido en el CPH2205

El 15 de diciembre el perfil de 30 tramos se detuvo con `PREFIX ISOLATION FAIL` y `RAM PREFIX STOP BEFORE DXE`. El texto pequeño de esa pantalla no permitió atribuir el fallo a bits concretos. El 24 de diciembre de 2026 (UTC), otra imagen de SEC tomó **cinco muestras en dos segundos** en modo recovery. Se contrastaron el inventario de LK, el mapa de los dos bancos y las relaciones de los consumidores con los proveedores del FDT antes de leer INFRACFG y SPM. La prueba terminó en SEC, sin escribir los registros, acceder a los intervalos candidatos ni iniciar Linux.

La [transcripción del teléfono](../evidence/lk-isolation-cph2205-2026-12-24.txt) muestra `FAULT 70 CHANGE 00 LAST 70`. Las cifras son hexadecimales. Cada palabra mantuvo su valor en las cinco muestras. Los bits 4, 5 y 6 de la máscara de fallo identifican las filas siguientes. El aviso heredado de LK tapa parte de las etiquetas de las últimas dos filas de cifras. Se restituyeron las etiquetas con el formato de SEC y se cotejaron los números con los glifos.

| Registro | Lectura | Bits requeridos de MD1 ausentes | Bits requeridos de CONN ausentes |
| --- | ---: | ---: | ---: |
| EN | `00000098` | 0 | `00046000` |
| ACK | `061C1098` | 0 | `00006000` |
| EN2 | `00000040` | 0 | `00000400` |
| ACK2 | `D1DC0440` | 0 | 0 |

Los campos de alimentación comprobados son compatibles con MD1 y CONN apagados y la pantalla encendida. Las [máscaras MT6779 de OPPO](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/drivers/clk/mediatek/clk-mt6779-pg.c#L247-L265) distinguen solicitudes y confirmaciones. Tener el bit 10 en ACK2 con ese bit ausente en EN2 es una razón para comprobar ambos. La [decodificación](../evidence/lk-isolation-cph2205-2026-12-24.json) reproduce la decisión del firmware. Esta muestra no demuestra actividad de DMA ni permite afirmar que el aislamiento se completó. **Los 182 400 KiB quedan excluidos**.

LK declaró libres ocho intervalos bajos de 512, 320, 192, 6 144, 16 384, 23 552, 509 568 y 8 128 KiB, en total 564 800 KiB. También coincidieron los 40 y 16 108 KiB de los [límites del segundo banco](../evidence/ram-rank-edges-2026-12-15.json). Estos valores describen el inventario de arranque. Los propietarios dinámicos y las reservas de la placa siguen condicionando su uso. Antes del ensayo EDGE, el último `MemTotal` medido con EDK2 era **3 971 340 KiB**.

**Restauración.** La batería marcó 100 % en la prueba y en la restauración. Fastboot confirmó la escritura de la copia original de recovery verificada por SHA-256. ADB confirmó el arranque completo de ColorOS F.72. La partición no se releyó. El ensayo no usó archivos en la microSD.

### Dos límites del segundo banco en QEMU

Los [doce arranques de control](../evidence/linux-edges-qemu-2026-12-24.json) usaron AAVMF y el mismo kernel e initramfs de RANK con `maxcpus=1`. Se mantuvieron los 256 MiB del segundo banco, los 96 MiB altos y la reserva de SSMR. La aplicación de prueba retuvo la última página de 4 KiB de DRAMC en las tres configuraciones. Primero retuvo ambos límites. Después entregó sólo `[0x1bf044000, 0x1bffff000)` y finalmente añadió `[0xffff6000, 0x100000000)`. El tipo `EfiUnusableMemory` modela las exclusiones exactas en la VM. La columna de CPU indica las descritas por QEMU.

| RAM en MiB | CPU | Control en KiB | Límite alto en KiB | Ambos en KiB |
| ---: | ---: | ---: | ---: | ---: |
| 6 400 | 2 | 5 170 428 | 5 186 508 | 5 186 548 |
| 6 400 | 8 | 5 169 612 | 5 185 692 | 5 185 732 |
| 7 168 | 2 | 5 943 036 | 5 959 116 | 5 959 156 |
| 7 168 | 8 | 5 942 220 | 5 958 300 | 5 958 340 |

EFI añadió 16 108 KiB altos y luego 40 KiB bajos. Linux ganó 16 080 y 40 KiB en `MemTotal`, respectivamente. El residuo fue cero en cada arranque. Estos **16 120 KiB útiles** se midieron en máquinas virtuales. La [prueba de SEC](#aislamiento-medido-en-el-cph2205) sólo contó los intervalos que LK declaraba libres. [Reproducción](BUILD.md#lectura-de-aislamiento-y-límites-del-segundo-banco)

### Ensayo EDGE en PC

SEC comprueba el mapa que LK entrega en ese arranque y el nodo `no-map` de DRAMC. Al plan RANK añade diez páginas que terminan en 4 GiB y 4 027 que terminan justo antes de `0x1bffff000`. Retiene cada tramo por separado, además del inicio del segundo banco y el hueco de 96 MiB. El plan tiene 42 recursos adicionales con 4 112 116 KiB en total. Los 30 tramos sujetos a la comprobación de aislamiento permanecen excluidos.

El ensayo de reservas bajo AAVMF con 6 400 y 7 168 MiB verificó dos patrones sobre 579 624 KiB bajos y 114 412 KiB altos. Rechazó identificadores y longitudes incorrectos, asignaciones ACPI en páginas retenidas, una escritura tardía en cada límite y la reutilización de una verificación fallida. La última página siguió inaccesible al asignador tras liberar los cuatro tramos. El modelo de exclusiones de la placa comprobó los recursos HOB, el mapa GCD y las traducciones de 233 729 páginas con entradas sintéticas.

Los [doce arranques con el diagnóstico EDGE](../evidence/linux-edge-media-qemu-2026-12-24.json) repitieron los totales anteriores con el mismo kernel y un initramfs que mide los límites y el tipo de la última página. Las cifras de la tabla son de máquinas virtuales. El perfil exige en la placa que DRAMC siga reservado y sin traducción, y que cada nuevo intervalo conserve su propietario hasta la última verificación anterior a la entrega. [Pruebas en PC](BUILD.md#ensayo-de-los-dos-límites-con-edge)

### Dos límites medidos en el CPH2205

El 24 de diciembre de 2026 el teléfono arrancó Linux ARM64 con el [perfil EDGE](https://github.com/h0nda1337/oppo-reno5-lite-cph2205-edk2-uefi/commit/2cfb99e00592974a28a76c709392a32310746896) y el mismo kernel que en [RANK](#segundo-banco-medido-en-el-cph2205). La [transcripción de Linux](../evidence/linux-edge-cph2205-2026-12-24.txt) procede de una foto de doce líneas. El [registro de la prueba](../evidence/linux-edge-cph2205-2026-12-24.json) distingue los contadores de Linux de las comprobaciones del equipo anfitrión. No hubo una foto independiente del barrido de firmware.

| Contador en KiB | RANK | EDGE | Cambio |
| --- | ---: | ---: | ---: |
| EFI por debajo de 4 GiB | 1 449 920 | 1 449 960 | +40 |
| EFI desde 4 GiB | 2 717 892 | 2 734 000 | +16 108 |
| EFI general | 4 167 812 | 4 183 960 | +16 148 |
| RAM presente en Linux | 4 307 356 | 4 323 504 | +16 148 |
| Reserva inicial de Linux | 339 484 | 339 512 | +28 |
| **Linux `MemTotal`** | **3 971 340** | **3 987 460** | **+16 120** |

`L 40` cubre las diez páginas anteriores a 4 GiB. En el extremo superior, `H 16100` y `A 8` completan los 16 108 KiB. RANK había registrado esos 8 KiB de recuperación ACPI en el intervalo de 96 MiB. En EDGE ese intervalo aporta los 98 304 KiB completos y `X 0 N 0` explica el cambio de ubicación. La página final de DRAMC permaneció reservada (`D 0`). Los 409 600 KiB de SSMR siguieron reservados y `B 0 P 0 S 0` mantienen fuera la banda de SSPM y los tramos de conectividad.

La cuenta `4 323 504 − 339 512 + 332 + 3 136 = 3 987 460 KiB` cierra sin residuo. El aumento útil de **15,74 MiB** coincide con la diferencia entre los controles y los dos extremos en los cuatro grupos de QEMU. El total de Linux en el teléfono equivale al **69,4 %** de la referencia de Android. El [desglose actualizado](../evidence/ram-budget-edge-2026-12-24.json) separa lo que falta en KiB.

```text
39 100 + 1 264 640 + (256 512 − 240) + 2 124 = 1 562 136  (Android − EFI)
1 562 136 + 196 500 = 1 758 636                            (Android − Linux)
```

Los saldos de 240 y 2 124 KiB son diferencias netas entre el perfil y la pantalla. El cálculo compara varios arranques y no habilita otras páginas. El [desglose de RANK](#límite-con-ssmr-reservado) conserva los valores anteriores.

Fastboot confirmó la escritura del recovery original. El anfitrión verificó el arranque completo de ColorOS F.72, retiró los dos archivos temporales de la microSD y comprobó que el cargador previo conservaba su huella. No hubo lectura posterior de la partición recovery.

### Espacio de la imagen en PC

El perfil **SLOT** prueba 36 MiB dentro del espacio que LK entrega a la imagen ARM64 que está ejecutando. Se añade a EDGE y mantiene los 30 tramos de radio fuera del plan. Solo cambia el tamaño en memoria que declara la imagen de este perfil. El archivo FD mide los mismos 8 MiB y el área de trabajo de DXE conserva sus 64 MiB.

**Propietario e intervalo.** El [protocolo de entrada ARM64](https://docs.kernel.org/arch/arm64/booting.html) distingue `text_offset` e `image_size` del tamaño del archivo. El [código de OPPO](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/arch/arm64/mm/init.c#L434-L445) reserva la imagen antes de procesar las solicitudes de memoria reservada. Los [recursos del kernel](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/arch/arm64/kernel/setup.c#L221-L224) y su [guion de enlazado](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/arch/arm64/kernel/vmlinux.lds.S#L141-L196) explican los 1 600 KiB de inicialización entre código y datos.

La [inspección de dos capturas de recovery](../evidence/kernel-slot-2026-12-24.json) contrasta el encabezado original F.72, los recursos, la traza de `memblock` y el inventario de LK. Las dos secuencias completas del registro de LK podrían ser copias. El archivo del kernel descomprimido tiene 38 860 800 bytes. Su espacio efectivo de 45 224 KiB va de `0x40080000` a `0x42caa000` sin incluir el extremo superior. La reserva aparece en el evento 8, antes de las seis solicitudes dinámicas. La única otra operación dentro de ese tramo libera los últimos 8 KiB en el evento 263. El ensayo deja fuera los últimos 168 KiB de la imagen original, incluidos esos 8 KiB.

| Tramo de `kernel_addr_mb` con fin exclusivo | MiB | Destino en SLOT |
| --- | ---: | --- |
| `40080000–40880000` | 8 | FD nativo |
| `40880000–42c80000` | 36 | Tramo adicional de la imagen de 44 MiB |
| `42c80000–43000000` | 3,5 | Excluido |
| `43000000–47000000` | 64 | Área de trabajo de DXE ya existente |
| `47000000–47c80000` | 12,5 | Excluido |

Antes de incorporar las páginas, SEC contrasta los 64 bytes del encabezado en memoria, los 14 bloques libres y los 23 propietarios. Exige un único `kernel_addr_mb` en la dirección y con el tamaño y el atributo de LK observados. Rechaza cualquier reserva tardía que cruce los 124 MiB, valida las reservas especiales y conserva las comprobaciones de EDGE. El barrido comprueba con dos patrones 616 488 KiB bajos y 114 412 KiB altos, incluidos los controles. Se mantienen las reservas de SSPM, SSMR y conectividad. La identidad del destino del kernel no demuestra que hayan cesado las transferencias DMA en otras regiones.

**Resultado en PC.** Las pruebas del inventario rechazaron cambios en cada byte del encabezado y cruces de reservas. Los barridos de EDK2 en dos máquinas virtuales conservaron los límites excluidos. En [doce arranques de Linux en QEMU](../evidence/linux-slot-qemu-2026-12-24.json) se mantuvieron los dos extremos de EDGE, con 6 400 y 7 168 MiB, 2 y 8 CPU virtuales y `maxcpus=1`. Cada grupo dio los mismos incrementos frente al control.

| Tramo incorporado | Δ EFI (KiB) | Δ MemTotal (KiB) | Coste adicional (KiB) |
| --- | ---: | ---: | ---: |
| Ninguno | 0 | 0 | 0 |
| Primeros 24 MiB | 24 576 | 24 528 | 48 |
| 36 MiB completos | 36 864 | 36 796 | 68 |

La ganancia simulada de **35,93 MiB** mide el efecto de variar el mapa con el mismo kernel y el mismo inicio mínimo. La VM carece del LK y de los periféricos del OPPO. [Reproducción del ensayo](BUILD.md#ensayo-del-espacio-de-la-imagen-con-slot).

### Espacio de la imagen medido en el CPH2205

El 24 de diciembre de 2026 Linux arrancó en el OPPO con el [perfil SLOT](https://github.com/h0nda1337/oppo-reno5-lite-cph2205-edk2-uefi/commit/79a791544329cc1c4e2eca115a91be2bc199781c). La [transcripción física](../evidence/linux-slot-cph2205-2026-12-24.txt) recoge las doce filas de Linux. La captura no muestra la pantalla anterior de EDK2. El [registro de la medición](../evidence/linux-slot-cph2205-2026-12-24.json) identifica el firmware y el par de archivos de la microSD. El kernel y el inicio mínimo coinciden con los de la simulación de SLOT.

| Contador en KiB | EDGE | SLOT | Cambio |
| --- | ---: | ---: | ---: |
| EFI por debajo de 4 GiB | 1 449 960 | 1 486 824 | +36 864 |
| EFI desde 4 GiB | 2 734 000 | 2 734 000 | 0 |
| EFI total | 4 183 960 | 4 220 824 | +36 864 |
| Presentes en Linux | 4 323 504 | 4 360 368 | +36 864 |
| Reserva inicial | 339 512 | 339 584 | +72 |
| `MemTotal` | 3 987 460 | **4 024 252** | **+36 792** |

`K 36864` contabiliza los 36 MiB completos. El resultado equivale a **3,838 GiB** utilizables y a un incremento de **35,93 MiB**. Los 72 KiB adicionales de la reserva de arranque explican la diferencia entre el incremento de EFI y el de Linux. El incremento medido en el OPPO fue 4 KiB menor que el simulado. Los contadores disponibles no identifican al solicitante de esa página de diferencia.

`D 0` mantiene reservada la página de DRAMC. `L 40`, `H 16100` y `A 8` coinciden con EDGE. Los 400 MiB de SSMR siguen reservados. El MiB fijo de SSPM no se suma a la RAM útil. La banda de SSPM y los tramos de conectividad siguen sin aportar páginas. El [balance frente a los 5 746 096 KiB de ColorOS](../evidence/ram-budget-slot-2026-12-24.json) cuenta el tramo de la imagen una sola vez.

```text
4 360 368 − 339 584 + 332 + 3 136 = 4 024 252            (Linux)
39 100 + 1 264 640 + (256 512 − 36 864 − 240) + 2 124
                                    = 1 525 272          (Android − EFI)
1 525 272 + 196 572                 = 1 721 844          (Android − Linux)
```

La escritura del recovery F.72 recibió confirmación de Fastboot. El anfitrión verificó la vuelta a ColorOS, retiró ambos archivos y comprobó la huella del cargador previo de la microSD. No hubo lectura posterior de la partición recovery. [Comprobación de la transcripción](BUILD.md#ensayo-del-espacio-de-la-imagen-con-slot)

### Desglose de tipos de memoria en PC

**24 de diciembre de 2026.** En la [foto física de SLOT](../evidence/linux-slot-cph2205-2026-12-24.txt) la memoria presente supera en 139 544 KiB al total EFI de uso general. Los [39 intervalos del plan](../evidence/linux-types-layout-2026-12-24.json) suman 1 486 584 KiB bajos y 2 736 124 KiB altos. La foto da 240 KiB más abajo y 2 124 KiB menos arriba. El FDT de referencia ocupa 236 KiB redondeados y el ramdisk de transporte cabe en una página. Si los 16 propietarios fijos aparecen como reservados con atributo WB, aportarían 137 420 KiB de los 139 544 KiB. Las cifras por sí solas no identifican los descriptores.

La variante [TYPES](BUILD.md#desglose-de-tipos-efi-con-el-mismo-firmware-slot) usa el mismo conjunto de páginas y la misma línea de arranque. Solo procesa el registro `efi=debug`, los contadores de arranque y los archivos de Linux que ya leía SLOT. Divide por dirección los descriptores validados y distingue los bytes ausentes de los cubiertos por tipos ajenos al total EFI de uso general. El atributo WB impreso describe el mapa EFI, sin implicar que SEC haya creado una traducción para cada página reservada.

| Campos en KiB salvo indicación | Cómo se comprueban |
| --- | --- |
| `N`, `X` | Número de descriptores y máscara hexadecimal de diferencias con la placa. |
| `EFI L H`, `C B L` | La suma baja y alta debe coincidir con la de memoria convencional, servicios de arranque y cargador. |
| `MEM PRESENT`, `BOOT R I` | `MemTotal = PRESENT − BOOT + R + I`. `R` e `I` son las liberaciones del initrd y de la inicialización del kernel. |
| `FIX S D` | Páginas fijas reservadas WB, reserva de SSMR y tipo EFI de la página final de DRAMC. |
| `F R U V` | Prefijos continuos de tipo Boot Data en los espacios de LK para el FDT y el ramdisk. `U` y `V` miden el resto de memoria general baja y alta exterior al plan. |
| `LOSS L H GAP` | Páginas del plan que faltan del total general a cada lado de los 4 GiB. `GAP` cuenta solo las que carecen de descriptor. |
| `RTC RTD A N`, `RES O WB` | Código y datos de ejecución, memoria recuperable de ACPI, NVS, reservada y otros tipos dentro del plan. Su suma más `GAP` debe coincidir con las dos pérdidas. `WB` cuenta por separado todos los descriptores con ese atributo. |
| `K E T Z` | Espacio del kernel, ACPI recuperable en el extremo alto, SWIOTLB y CMA. `E` ya está incluido en `A`. |

La máscara distingue `01` falta de WB en el plan, `02` reservas fijas, `04` SSMR, `08` búferes de LK, `10` otros descriptores dentro de la DRAM, `20` memoria exterior inesperada, `40` controles de SLOT y `80` tipo o atributo inesperado en las pérdidas. Una diferencia no concede permiso para probar otras páginas.

**Simulación.** En [12 arranques de Linux con AAVMF](../evidence/linux-types-qemu-2026-12-24.json) se cruzaron 6400 y 7168 MiB con 2 y 8 CPU virtuales anunciadas. Linux usó una CPU. Se retuvieron 36, 12 o 0 MiB como `Unusable` dentro del plan. El diagnóstico los contó como otros tipos, con cero páginas ausentes. Las cuatro series ganaron respectivamente 24 528 y 36 796 KiB de `MemTotal` sobre su control. La página final de DRAMC se simuló con tipo 8, distinto del tipo 0 de la placa. El ensayo de registros sintéticos también cubre 96 divisiones de un descriptor, un hueco de una página y cambios de atributos. Ninguna de estas mediciones aumenta el total físico del OPPO.

### Repetición de EDGE y SLOT con EDK2 en QEMU

**24 de diciembre de 2026, solo PC.** Los [resultados de la máquina virtual](../evidence/linux-ram-virt-2026-12-24.json) coincidieron con las doce filas de [EDGE](../evidence/linux-edge-cph2205-2026-12-24.txt) y las doce de [SLOT](../evidence/linux-slot-cph2205-2026-12-24.txt). El [procedimiento de repetición](BUILD.md#repetición-de-edge-y-slot-con-edk2-en-qemu) produjo las mismas huellas de ambos firmwares virtuales en dos compilaciones independientes. El cambio de perfil añadió 36 864 KiB de memoria general en EFI y 72 KiB de reservas al inicio de Linux. Ambas mediciones dan **36 792 KiB más en `MemTotal`**. La diferencia de 4 KiB respecto a la proyección anterior con AAVMF desapareció al usar el perfil nativo.

| En KiB | EDGE en QEMU | SLOT en QEMU |
| --- | ---: | ---: |
| RAM del sistema en HOB y GCD | 4 186 084 | 4 222 948 |
| Páginas retenidas hasta cargar la imagen | 376 596 | 413 460 |
| EFI general justo antes de `StartImage` | 4 183 968 | 4 220 832 |
| EFI general observada desde Linux | 4 183 960 | 4 220 824 |
| Páginas presentes en Linux | 4 323 504 | 4 360 368 |
| Reserva al inicio | 339 512 | 339 584 |
| `MemTotal` | 3 987 460 | 4 024 252 |

**Dónde aparecen los 2 124 KiB altos en la simulación.** En el tercer arranque, TYPES conservó el firmware y el kernel de SLOT. Linux contó 1 152 KiB de código runtime, 960 KiB de datos runtime y 12 KiB de ACPI recuperable. DXE ya mostraba 4 KiB de ACPI antes de `StartImage`. Los otros 8 KiB aparecieron en el extremo alto en el mapa de Linux. En la parte baja, el FDT y el ramdisk de transporte sumaban los 240 KiB adicionales. La identidad del ensayo queda así, en KiB.

```text
4 222 708 + 236 + 4                    = 4 222 948   sistema
4 222 948 − 1 152 − 960 − 12           = 4 220 824   EFI general
4 222 948 + 137 420                    = 4 360 368   presente
4 360 368 − 339 584 + 332 + 3 136      = 4 024 252   MemTotal
```

**Controles por dirección.** Se compararon cinco mapas EFI, antes y después del barrido, después de instalar ACPI, antes de cargar Linux y antes de iniciarlo. Tras el barrido se cotejaron los recursos y las asignaciones HOB, el GCD y las traducciones de lectura para las 1 572 864 páginas de los 6 GiB. En la simulación de SLOT la MMU describió 4 223 464 KiB con caché WB, incluidos 516 KiB de registros fijos, y 35 712 KiB de framebuffer sin caché. Las consultas de traducción fallaron donde se esperaba, en 2 032 280 KiB sin mapear. Consultar una traducción no lee el contenido. Solo los tramos previstos pasaron por los dos patrones de memoria, 694 036 KiB para EDGE y 730 900 KiB para SLOT.

La única repetición de una asignación de código era un bloque de 156 KiB con un HOB de asignación y otro de módulo. Se contó una sola vez tras comprobar su tipo, su ubicación en la memoria inicial y el identificador de módulo. El disco FAT simulado ocupó 65 536 KiB de `LoaderData` antes de iniciar Linux. El contador de memoria general incluye las páginas del cargador. La división entre tipos puede cambiar según dónde se cargue la imagen.

**Límites.** Se usaron una máquina `virt` de ocho CPU con `maxcpus=1`, GICv3, temporizadores y ACPI adaptados al emulador, un sustituto del watchdog y un disco virtual de solo lectura. No se activaron MSDC, PMIC, módem ni coprocesadores del teléfono. La coincidencia de las dos pantallas valida esta comparación de RAM. El desglose de TYPES, las traducciones y las cinco muestras de DXE siguen pendientes de medición física. Se conserva la reserva de 409 600 KiB de SSMR, las 16 reservas fijas y los huecos del plan.


### Contabilidad de Linux por página en QEMU

**24 de diciembre de 2026, solo simulación.** Se comparó el mapa que recibió el kernel con los registros de `memblock` y las banderas de las páginas en el mismo arranque. Los controles de [EDGE y SLOT](#repetición-de-edge-y-slot-con-edk2-en-qemu) conservan las medidas de las fotos. El nuevo inicio mínimo es exclusivo de QEMU. El detalle de esta tabla aún requiere verificación en la placa. [Resultados agregados](../evidence/linux-ram-pages-2026-12-24.json) y [procedimiento](BUILD.md#contabilidad-de-linux-por-página-en-qemu).

| Diferencia de EFI general a `MemTotal`, en KiB | EDGE | SLOT |
| --- | ---: | ---: |
| Búfer SWIOTLB | 65 536 | 65 536 |
| Código y datos de la imagen del kernel según `/proc/iomem` | 34 752 | 34 752 |
| Metadatos de las páginas, `memmap_alloc` | 79 872 | 79 872 |
| Tablas de páginas tempranas | 8 164 | 8 236 |
| Tablas hash del sistema | 6 144 | 6 144 |
| Primer bloque para las ocho CPU | 1 088 | 1 088 |
| Metadatos de SWIOTLB en páginas enteras | 768 | 768 |
| Reservas pequeñas y páginas compartidas | 172 | 172 |
| Última página parcial del `initrd` | 4 | 4 |
| **Total retenido dentro de EFI general** | **196 500** | **196 572** |

**Por qué se ganaron 35,93 MiB.** Las 9 216 páginas de los 36 MiB añadidos quedaron bajo la gestión de Linux. Fuera del tramo se incorporaron 8 KiB y se retuvieron 80 KiB que en el control eran administrables. Al repetir ambos arranques con `memblock=debug`, la traza registró 18 asignaciones adicionales de 4 KiB de [`early_pgtable_alloc`](https://github.com/torvalds/linux/blob/v6.12/arch/arm64/mm/mmu.c#L102-L116). Coinciden con 18 ventanas más de 2 MiB. La cantidad de secciones de 128 MiB con páginas presentes siguió en 39, con 2 MiB por sección en la [reserva de estructuras de página](https://github.com/torvalds/linux/blob/v6.12/mm/sparse.c#L469-L502). La suma de las otras categorías se mantuvo constante.

**Qué ocupan los 8 KiB altos.** El registro `efi=debug` identifica el búfer del mapa de EFI dentro de las dos páginas nuevas de tipo `EfiACPIReclaimMemory`. En SLOT, 102 descriptores de 48 bytes sumaron 4 896 bytes. Se cotejaron las páginas que cubre ese búfer y la página distinta del RSDP instalada antes de cargar Linux. [Linux conserva las páginas recuperables de ACPI en este arranque](https://github.com/torvalds/linux/blob/v6.12/drivers/firmware/efi/efi-init.c#L187-L194). Ya estaban fuera de EFI general y no se vuelven a descontar en la tabla.

**Cómo se concilian los totales de SLOT.** De los 4 360 368 KiB presentes, Linux marcó 139 532 KiB como `NOMAP`, que incluyen 137 420 KiB fijos y 2 112 KiB de runtime. En las zonas restantes, 4 220 836 KiB, las páginas reservadas sumaron 196 584 KiB, incluidos los 12 KiB de ACPI. El resto coincide con `MemTotal`, 4 024 252 KiB. Los 65 536 KiB de CMA seguían en la lista de reservas de `memblock`, pero formaban parte del total gestionado. También se encontraron 10 064 KiB con la marca de reserva fuera de la memoria presente. Se excluyeron antes de calcular los totales. La marca por sí sola no identifica RAM utilizable.

**Controles.** El verificador cotejó las asignaciones y liberaciones con [`memblock`](https://docs.kernel.org/6.12/core-api/boot-time-mm.html) antes de redondear. Se contó una sola vez la doble reserva del mapa EFI. El informe distingue los eventos con llamada identificada, dos peticiones sin etiqueta inmediata y un intervalo ya existente en el primer volcado. Cuando varias reservas comparten página se cuentan juntas. La marca interna [`KPF_RESERVED`](https://github.com/torvalds/linux/blob/v6.12/include/linux/kernel-page-flags.h#L10) se verificó en las cabeceras de la versión ensayada. No se presupone estable en otros kernels.

**Control de alineación.** Un arranque de control conservó exactamente el archivo CPIO y completó con ceros la última página comprimida. La [liberación del inicio mínimo](https://github.com/torvalds/linux/blob/v6.12/init/initramfs.c#L592-L602) retiró el intervalo redondeado de `memblock`. [El recuento de páginas liberadas](https://github.com/torvalds/linux/blob/v6.12/mm/page_alloc.c#L5448-L5455) solo incluyó páginas completas. `MemTotal` subió 4 KiB. Es una variación entre dos archivos de la simulación. Se conserva el valor físico original.
### AUDIT v2 en el CPH2205

**25 de diciembre de 2026, placa física.** La [transcripción de la pantalla](../evidence/linux-audit-cph2205-2026-12-25.txt) y los [contadores verificados](../evidence/linux-audit-cph2205-2026-12-25.json) corresponden a un arranque en el OPPO. Se usó la [imagen nativa v2](#nombre-del-firmware-durante-el-arranque-de-linux), con el mismo conjunto de páginas que [SLOT](#espacio-de-la-imagen-medido-en-el-cph2205). Linux volvió a medir **4 024 252 KiB**. Se conservaron las reservas de SSPM, SSMR y conectividad.

| Qué midió el diagnóstico | Resultado en la placa |
| --- | ---: |
| Recursos y asignaciones HOB, intervalos GCD | 64, 37, 173 |
| Consultas de traducción en las dos rondas | 3 145 728 |
| Memoria convencional antes del barrido y antes de `StartImage` | 3 791 312 y 4 166 720 KiB |
| Descriptores del mapa final, indicadores de discrepancia | 101, `00` |
| EFI general por debajo y por encima de 4 GiB | 1 486 824 y 2 734 000 KiB |
| Runtime en nueve intervalos, código y datos | 1 152 y 960 KiB |
| ACPI, incluida la copia del mapa | 12 KiB, de ellos 8 KiB del mapa |

El [comprobador de Linux](../scripts/qemu-hardware/linux-audit.c) contrastó el RSDP, las regiones de runtime y los tipos y atributos del mapa con la información de DXE. Los 101 descriptores de 48 bytes suman 4 848 bytes y ocupan dos páginas. El recuento de traducciones cubre dos veces las 1 572 864 páginas de la DRAM. El barrido de datos se limita a 730 900 KiB. La foto recoge el resultado de las comprobaciones y los totales. No permite reconstruir cada dirección ni observar DMA.

**La diferencia de 139 544 KiB queda explicada.** Entre los 4 220 824 KiB de EFI general y los 4 360 368 KiB presentes hay 137 420 KiB de reservas fijas con atributo WB, 2 112 KiB de runtime y 12 KiB de ACPI. La reserva separada de SSMR suma 409 600 KiB y queda fuera de esa cuenta. En Linux se cumple `4 360 368 − 339 588 + 336 + 3 136 = 4 024 252`. Frente a SLOT, tanto la reserva de arranque como la liberación del `initrd` subieron 4 KiB y se compensaron. Faltan 170 052 KiB para 4 GiB útiles y 1 721 844 KiB para la referencia de ColorOS.

**Regreso a Android.** Fastboot confirmó la escritura del recovery original. ADB verificó el arranque de ColorOS F.72. Se retiraron los dos archivos de AUDIT y se comprobó que la huella del cargador de la microSD siguiera intacta. La partición recovery no tuvo una segunda lectura. [Validación de la transcripción](BUILD.md#auditoría-de-slot-entre-dxe-y-linux)

### El firmware nativo de AUDIT en QEMU

**25 de diciembre de 2026, simulación en la PC.** QEMU ejecutó los mismos bytes de `OPPONATIVE.fd`, `LINUX.EFI` e `INITRD.GZ` que se usaron en la [prueba física](#audit-v2-en-el-cph2205). El [registro de ocho arranques](../evidence/ram-machine-2026-12-25.json) incluye las tres huellas. El [modelo de prueba](../scripts/qemu-hardware/native-ram) sustituye periféricos en QEMU. El firmware conserva su entrada nativa, ACPI, controlador de pantalla, ruta de alimentación y lectura de microSD. [Cómo reproducirlo](BUILD.md#el-firmware-nativo-de-audit-en-qemu)

| Lectura | OPPO | QEMU con el mismo FD | OPPO menos QEMU |
| --- | ---: | ---: | ---: |
| Descriptores aceptados | 101 | 97 | +4 |
| KiB convencionales antes del barrido | 3 791 312 | 3 791 316 | −4 |
| KiB convencionales antes de `StartImage` | 4 166 720 | 4 166 728 | −8 |
| KiB generales de EFI | 4 220 824 | 4 220 824 | 0 |
| KiB utilizables de Linux | 4 024 252 | 4 024 252 | 0 |

Coincidieron 29 de los 32 campos que devuelve el [lector de AUDIT](../scripts/linux_ram_audit.py), incluidos tres valores calculados. Los tres primeros renglones de la tabla reúnen todas las diferencias. La comparación de totales deja abierta la distribución física de los descriptores.

**Qué siguió TCG.** En dos arranques EL1, con y sin observadores, coincidieron las doce filas de Linux, las lecturas de la tarjeta y el reinicio. Al entrar en SEC, `PC` era `0x40080000` y `X0` contenía `0x57300000`, la dirección del árbol de LK simulado. La primera instrucción de la entrada de Linux observada tras el cargador EFI se ejecutó en `0x19cb240f0` con `X0 = 0x1bfd90000`. Estas direcciones corresponden al invitado.

- DXE leyó 64 recursos y 37 asignaciones HOB. Se comprobaron 173 intervalos GCD y dos rondas de traducción de toda la DRAM. Durante el barrido de 730 900 KiB, el observador cotejó dos patrones de 93 555 200 palabras de 64 bits por pasada. Las 31 franjas suman 317 440 KiB y los otros cinco intervalos, 413 460 KiB.
- Las diez lecturas de las tablas de traducción en cinco etapas localizaron 25 páginas de tablas por debajo de 4 GiB y tres por encima. En la ventana de observación hubo 7 111 entradas terminales y cero escrituras de CPU sobre las tablas activas.
- En la última etapa de BDS, en la primera consulta completa del cargador y en el mapa aceptado hubo respectivamente 93, 94 y 97 descriptores. La memoria convencional pasó de 4 166 728 a 4 166 716 y después a 4 164 284 KiB. La diferencia de 2 444 KiB corresponde a 2 436 KiB de datos del cargador y 8 KiB de mapa. La base `0x19ae00000` de la imagen ya estaba alineada. El cargador evitó la segunda copia de 37 MiB que se observó en la variante de UART.
- La última clave fue la que aceptó `ExitBootServices`. La copia del mapa se conservó hasta la entrada de Linux. El observador registró lecturas de los 97 descriptores y de los nueve campos virtuales de runtime. El seguimiento de accesos de CPU deja fuera el DMA.

**Qué se comprobó de la tarjeta.** En [cuatro arranques adicionales](../evidence/ram-layouts-2026-12-25.json), cada disco virtual de 64 MiB contenía los mismos dos archivos. Se verificaron las cadenas de ambos archivos y las dos copias de la FAT. Las lecturas cubrieron los 73 696 sectores del kernel y los 675 del archivo de inicio. Con FAT16 hubo 74 969 lecturas y con FAT32, 75 162. Empezar el volumen en el sector 0 o tras una MBR en el 2 048 cambió los sectores visitados. Ninguna de las cuatro variantes cambió una fila de AUDIT. El ensayo no identifica el formato de la microSD real.

**Dónde se detuvo el firmware.** Los otros seis casos de la primera serie terminaron con reinicio sin entregar el control a Linux. Se probó una entrada EL2, una selección de pines incorrecta, CRC de la consulta de alimentación, ausencia de tensión simulada, rechazo del modo de cuatro bits y CRC de datos. En EL2, DXE ya había consultado los sectores 0, 1 y 64 a 67 al llegar a la comprobación de CPU de BDS. Los sectores de los archivos quedaron intactos y sin leer. En el fallo de tensión el modelo registró la reversión de los cinco cambios. En los fallos de ancho de bus y CRC de datos, las salidas simuladas permanecieron activas hasta el reinicio.

**Límites.** QEMU ofrece ocho Cortex-A55 virtuales y Linux usa un solo procesador. El árbol sintético describe los seis A55 y dos A75 previstos en la placa. El invitado ve PSCI 1.1 con SMC y `SRE=7`. En la placa se observaron PSCI 1.0 y `SRE=1`. La máquina simula registros de pantalla, reloj, I²C, alimentación y MSDC1 con PIO. La selección de cuatro bits y 13 MHz solo verifica la ruta del código. Quedan fuera de la simulación la estabilidad eléctrica, las frecuencias reales y el aislamiento de los propietarios de RAM.

Hay un aviso de QEMU por arranque completo. Linux [consulta `GICD_TYPER2`](https://github.com/torvalds/linux/blob/v6.12/drivers/irqchip/irq-gic-v3.c#L1933-L1938) en el [desplazamiento `0xc`](https://github.com/torvalds/linux/blob/v6.12/include/linux/irqchip/arm-gic-v3.h#L14). El [distribuidor de QEMU 10.0.13](https://github.com/qemu/qemu/blob/v10.0.13/hw/intc/arm_gicv3_dist.c#L850-L889) devuelve cero para esa lectura. El verificador exige ese único aviso en los casos completos y ninguno en los seis reinicios previos.

**Regresión del modelo anterior.** Al compartir los observadores de patrones y tablas, se repitieron [129 arranques de control y rechazo](../evidence/ram-watch-v2-2026-12-25.json), [dos de tablas](../evidence/ram-tables-2026-12-25.json), [dos de salida EFI](../evidence/ram-exit-2026-12-25.json) y [cuatro de reutilización bajo carga](../evidence/ram-reuse-2026-12-25.json). Los mapas aceptados y las reservas coinciden con los del 24 de diciembre. El número de accesos y las páginas que elige el asignador de Linux pueden variar. Se conservan los dos juegos de resultados.

### Memoria de Linux bajo carga con BANK

**Qué mide BANK.** El [inicio mínimo](../scripts/qemu-hardware/linux-bank.c) se ejecuta después de AUDIT v2. Mantiene el barrido previo de 730 900 KiB, el mapa autorizado y las exclusiones de SLOT. Linux solicita una sola asignación anónima privada de 3,5 GiB. Antes de empezar exige una CPU en línea, páginas de 4 KiB, cero intercambio y al menos 256 MiB libres por encima del tamaño solicitado. La dirección virtual de 64 GiB permite seguir el bucle en TCG. Linux elige los marcos físicos.

Las dos pasadas contrastan la dirección virtual de cada palabra con una máscara y su complemento. [`pagemap` y `kpageflags`](https://docs.kernel.org/6.12/admin-guide/mm/pagemap.html) comprueban que las 917 504 páginas son distintas, privadas, anónimas y estables entre las dos lecturas. Se rechazan páginas compuestas y enormes. El diagnóstico consulta metadatos de página y solo escribe patrones en la memoria privada que obtuvo del kernel. La identificación de las páginas reservadas depende del [bit interno de esta versión](https://github.com/torvalds/linux/blob/v6.12/include/linux/kernel-page-flags.h#L10) y de [cómo Linux publica las marcas](https://github.com/torvalds/linux/blob/v6.12/fs/proc/page.c#L108-L195). La suma de marcos gestionados debe coincidir con `MemTotal` y con las zonas.

| Fila | Lectura |
| --- | --- |
| `N`, `PASS` | Descriptores y pasadas completas |
| `M`, `U` | KiB gestionados y asignados a la carga. `L` y `H` separan direcciones por debajo de 4 GiB y a partir de ese límite |
| `TYPES` | Nueve pares hexadecimales en orden EFI 0, 1, 2, 3, 4, 5, 6, 7 y 9. Cada par cuenta descriptores |
| `LD`, `BS`, `F` | KiB de código y datos del cargador, de servicios de arranque y de RAM convencional en el mapa final |
| `TAIL`, `RANK`, `SLOT`, `GAP`, `E` | En cada área, KiB gestionados y KiB que usó la carga. `RANK` abarca la ventana de 256 MiB. `E` agrupa los dos extremos, con 8 KiB de mapa ACPI fuera del total gestionable |
| `PCP`, `FREE` | Listas libres de la CPU y `MemFree`, al inicio, bajo carga y un segundo después de liberar la asignación |

**Liberación.** Tras `munmap`, se comprueba con `mincore` que la primera página ya no está mapeada y con `pagemap` que desapareció toda la asignación. Se exige que `AnonPages` y la suma de `buddyinfo` y las listas por CPU regresen a sus valores iniciales con un margen máximo de 1 MiB. `MemFree` y `buddyinfo` también se contrastan, con el mismo margen por el desfase entre lecturas. Al mostrar el resultado se puede sumar `FREE` y `PCP`. El [ajuste periódico de las listas locales](https://github.com/torvalds/linux/blob/v6.12/mm/vmstat.c#L780-L795) puede [devolver páginas de forma gradual](https://github.com/torvalds/linux/blob/v6.12/mm/page_alloc.c#L2184-L2208). Por eso una lectura aislada de `MemFree` justo después de liberar el búfer puede dar una impresión equivocada.

**25 de diciembre, dos arranques en QEMU.** El [registro del ensayo](../evidence/ram-banks-2026-12-25.json) conserva ambas pantallas. Las dos dieron 1 421 288 KiB gestionados por debajo de 4 GiB y 2 602 964 KiB por encima. De los 730 900 KiB del barrido, 634 612 KiB entraron en la memoria gestionada. El mapa de 97 descriptores coincidió byte por byte con el de AUDIT v2 en el arranque instrumentado.

| Medición en KiB | Con observadores TCG | Sin observadores |
| --- | ---: | ---: |
| Carga por debajo de 4 GiB | 1 139 340 | 1 139 592 |
| Carga a partir de 4 GiB | 2 530 676 | 2 530 424 |
| De la carga, en los intervalos del barrido | 609 280 | 617 472 |
| Libres, sumando `FREE` y `PCP` antes | 4 000 620 | 4 000 588 |
| Libres durante la carga | 323 420 | 323 388 |
| Libres después | 4 000 620 | 4 000 588 |

El [observador de los dos bucles](../scripts/qemu-hardware/ram-load-watch.c) comprobó 939 524 096 escrituras y otras tantas lecturas de 64 bits. Los totales por región coincidieron con los que comunicó Linux. La carga reutilizó 6 812 KiB de código y 3 216 KiB de datos de los servicios de arranque, además de 3 659 988 KiB de RAM convencional. Esta traza corresponde al modelo. [Reproducción](BUILD.md#prueba-de-memoria-de-linux-con-bank)

### BANK en el CPH2205

**25 de diciembre de 2026.** El OPPO completó las dos pasadas de BANK sobre 917 504 páginas distintas de 4 KiB sin intercambio. El [registro de la placa](../evidence/linux-banks-cph2205-2026-12-25.json) vincula la [transcripción de las doce filas](../evidence/linux-banks-cph2205-2026-12-25.txt) con las huellas del firmware, el kernel y el archivo de inicio. El FD y el kernel coinciden con los de [AUDIT v2](#audit-v2-en-el-cph2205). La prueba conservó sus 101 descriptores y los 4 024 252 KiB de `MemTotal`.

| Región | Gestionados (KiB) | En la carga (KiB) |
| --- | ---: | ---: |
| Por debajo de 4 GiB | 1 421 288 | 1 139 340 |
| Desde 4 GiB | 2 602 964 | 2 530 676 |
| **Total** | **4 024 252** | **3 670 016** |

**Dentro de esas cifras**, Linux gestionó 679 732 de los 730 900 KiB comprobados antes por el firmware. La carga usó 631 460 KiB de ese subconjunto. Quedaron fuera de la gestión de Linux 51 168 KiB del barrido. Las cifras pertenecen a un arranque con una CPU en línea.

| Parte del barrido | Gestionados (KiB) | En la carga (KiB) |
| --- | ---: | ---: |
| `TAIL` | 317 440 | 317 440 |
| `RANK` | 262 144 | 253 952 |
| `SLOT` | 36 864 | 36 864 |
| `GAP` | 62 784 | 23 204 |
| Extremos `E` | 500 | 0 |

**Al liberar la memoria.** `FREE` bajó en 91 952 KiB entre las lecturas inicial y final. Las listas por CPU crecieron en esos mismos 91 952 KiB. Las sumas fueron 4 000 440 KiB antes de la carga, 323 240 durante la prueba y 4 000 440 al terminar. La asignación desapareció de `pagemap`. El saldo es agregado y los contadores se tomaron en instantes sucesivos.

**Los cuatro descriptores adicionales.** Frente al [arranque instrumentado con el mismo FD](../evidence/ram-banks-2026-12-25.json), la placa mostró un descriptor más de código del cargador (+37 888 KiB), dos más de datos de servicios de arranque (+16 KiB) y uno más de memoria convencional (−37 904 KiB). Los cinco tipos de uso general siguieron sumando 4 220 824 KiB. La diferencia de código coincide con el tamaño de la segunda copia observada en la simulación con UART. La pantalla física no contiene las direcciones que permitirían confirmar una reubicación. De los intervalos del barrido, solo `GAP` cambió su cantidad gestionada (+45 120 KiB). El total gestionado a cada lado de 4 GiB se mantuvo.

**Cierre de la sesión.** Fastboot confirmó la escritura del recovery original. Se comprobó el arranque de ColorOS F.72, se retiraron ambos archivos temporales y se verificó la huella del cargador de la microSD. La partición de recovery quedó sin lectura posterior. Siguen vigentes las exclusiones de SSPM, SSMR y conectividad. La prueba no autoriza liberar reservas ni acredita estabilidad prolongada.

### El orden del directorio y la posición del kernel

**25 de diciembre de 2026, QEMU con el FD nativo de AUDIT v2.** El [ensayo de seis arranques](../evidence/ram-order-2026-12-25.json) aisló una diferencia que los [cuatro formatos de disco](#el-firmware-nativo-de-audit-en-qemu) habían dejado abierta. La misma imagen de FAT16 contenía `EFI` y 27 archivos vacíos con nombres cortos. Al mover la entrada `EFI` del principio al final de esa lista, solo cambiaron los sectores 511 y 512. Se conservaron los nombres, los datos, las cadenas de clústeres y la cantidad de lecturas. Los arranques de AUDIT con y sin observador coincidieron para cada orden. [Cómo repetirlo](BUILD.md#orden-del-directorio-en-fat16)

| Medida en el invitado | `EFI` al principio | `EFI` al final |
| --- | ---: | ---: |
| KiB convencionales antes de cargar la imagen | 3 791 220 | 3 791 212 |
| Base de la imagen PE | `0x19ae00000` | `0x19adf0000` |
| Base del kernel que entró en ejecución | `0x19ae00000` | `0x1a3a00000` |
| Descriptores en `StartImage`, primera lectura y salida | 93 → 94 → 97 | 94 → 95 → 101 |
| Código del cargador al salir (KiB) | 37 952 | 75 840 |
| Datos de servicios de arranque al salir (KiB) | 7 156 | 7 172 |
| Memoria convencional al salir (KiB) | 4 164 284 | 4 126 380 |
| `MemTotal` (KiB) | 4 024 252 | 4 024 252 |

[El controlador FAT de EDK2](https://github.com/tianocore/edk2/blob/b03a21a63e3bd001f52c527e5a57feddb53a690b/FatPkg/EnhancedFatDxe/DirectoryManage.c#L305-L415) asigna memoria para las entradas y sus nombres mientras busca un archivo. La primera diferencia de memoria convencional entre las cinco lecturas del mapa apareció antes de `LoadImage`, con una caída de 8 KiB. La base PE se desplazó 64 KiB y dejó de estar alineada a 2 MiB. [El cargador EFI de Linux](https://github.com/gregkh/linux/blob/v6.12.117/drivers/firmware/efi/libstub/kaslr.c#L97-L145) usó una segunda región de 37 MiB. Se comprobó el salto a la nueva base a partir de la cabecera ARM64 y del contador de programa. Otros 8 KiB del primer búfer del mapa pasaron a datos de servicios de arranque. Los cinco tipos de uso general sumaron **4 220 824 KiB** en ambos casos.

**Control del observador.** La [repetición de BANK con la raíz original](../evidence/ram-banks-replay-2026-12-25.json) conservó byte por byte el mapa aceptado de 97 descriptores. Con el observador actualizado, la carga instrumentada ocupó tres páginas más a partir de 4 GiB y tres menos por debajo. Se conserva el registro original para la comparación física. Los [intervalos de la simulación](../scripts/ram_order_ranges.py) reproducen las huellas del mapa anterior y posterior al cambio de los nueve campos virtuales de runtime.

Con la misma versión del observador se repitieron [cuatro arranques de la variante con UART](../evidence/ram-reuse-order-2026-12-25.json) con entrada desde EL1 y EL2. En los cuatro se mantuvieron los mismos 98 descriptores, las reservas de Linux y los 679 732 KiB gestionados del barrido. La carga de 3,5 GiB ocupó entre 626 264 y 641 680 KiB del barrido. Se mantienen los informes previos porque las páginas elegidas por Linux varían entre arranques.

**Comparación con el teléfono.** Con `EFI` al final, [AUDIT físico](#audit-v2-en-el-cph2205) y la simulación difirieron solo en `PRE`. La placa tenía 4 KiB convencionales menos antes del barrido, cuando todavía no se había accedido al directorio. En las dos repeticiones virtuales de [BANK](#bank-en-el-cph2205) coincidieron con la placa los recuentos por tipo, los KiB de uso general por tipo y la memoria gestionada de cada tramo. Las páginas concretas que ocupó el proceso variaron. El experimento aporta una explicación posible de las cifras. El orden del directorio físico y las direcciones de la placa no se midieron en BANK.

### Posición del kernel y memoria retenida con PLACE

**25 de diciembre de 2026, QEMU.** [Cuatro arranques de PLACE](../evidence/ram-place-2026-12-25.json) mantuvieron el FD nativo de AUDIT v2, el kernel de BANK y las dos raíces FAT16 de [ORDER](#el-orden-del-directorio-y-la-posición-del-kernel). Se cambió el programa de inicio de Linux. Cada panel coincidió con el de su repetición sin observador. En los arranques instrumentados se comprobaron las direcciones de ejecución en TCG y el mapa aceptado durante `ExitBootServices()`. [Reproducción en la PC](BUILD.md#posición-del-kernel-y-memoria-retenida-con-place)

| Campo del panel | Una imagen | Dos imágenes |
| --- | ---: | ---: |
| Reserva PE sin alinear | `0x19adf1000` | `0x19adef000` |
| Base PE inferida a 64 KiB | `0x19ae00000` | `0x19adf0000` |
| Código de Linux según `iomem` | `0x19ae00000` | `0x1a3a00000` |
| Primer descriptor del mapa | `0x1bfffc040` | `0x1bfffa040` |
| Descriptores iguales a la primera y segunda referencia | 97 y 88 | 88 y 101 |
| KiB retenidos de los tipos EFI 1, 2, 3, 4 y 7 | 34 752 / 2 096 / 0 / 4 / 159 720 | 72 704 / 2 096 / 0 / 12 / 121 760 |
| KiB gestionados en la reserva PE original | 3 200 | 0 |
| KiB gestionados dentro de `GAP` | 17 664 | 62 784 |

En ambos casos Linux gestionó **4 024 252 KiB** y retuvo **196 572 KiB** del total EFI de uso general. Con dos imágenes aumentó en 37 952 KiB la parte retenida del código del cargador y en 8 KiB la de los datos de arranque. La parte retenida de memoria convencional cayó en 37 960 KiB. El desplazamiento cambió qué páginas se podían usar y dejó igual su cantidad. La reserva PE original quedó enteramente fuera del conjunto gestionado en ese arranque.

**Cómo leer las doce filas.** El [programa de inicio](../scripts/qemu-hardware/linux-place.c) contrasta los [descriptores registrados por Linux](https://github.com/gregkh/linux/blob/v6.12.117/drivers/firmware/efi/efi-init.c#L163-L173) con los [límites de código y datos en ARM64](https://github.com/gregkh/linux/blob/v6.12.117/arch/arm64/kernel/setup.c#L206-L209). Las direcciones y las máscaras están en hexadecimal.

- `N` cuenta descriptores y `R` reservas de código del cargador. `PE` en la segunda fila es el inicio de la asignación. `A` se calcula por alineación. `K` y `D` corresponden a los recursos de código y datos de Linux. `COPY` indica la segunda región de 37 MiB si existe. `MAP` apunta al primer descriptor.
- `EQ` cuenta coincidencias de tipo, intervalo físico y atributos con cada una de las dos tablas. `ORD` exige además la misma posición en la tabla seleccionada según `R`. `MASK` reúne los tipos que faltan o sobran. `DIFF` identifica desde 1 el primer descriptor sin pareja, `T` su tipo y `FROM` y `TO` sus extremos con fin exclusivo. Cero en `DIFF` indica que todos tienen pareja. `CRC` se calcula sobre descriptores reconstruidos con relleno y dirección virtual a cero. Sirve para detectar errores al transcribir. La igualdad se comprueba entrada por entrada.
- `PRE` y `END` son los KiB convencionales antes del barrido y antes de iniciar la imagen. `MEM`, `L` y `Z` dan el total gestionado, la parte inferior a 4 GiB y el tamaño de SWIOTLB. `H` desglosa por tipo los KiB retenidos. El segundo `PE` y `GAP` cuentan KiB gestionados en sus respectivos intervalos. `INIT` son los 3 136 KiB liberados por Linux dentro de la imagen activa.
- El recuento lee los indicadores de 1 572 864 páginas con la interpretación de [BANK](#memoria-de-linux-bajo-carga-con-bank). No lee su contenido. Se mantiene el barrido previo de 730 900 KiB y se omite la carga de 3,5 GiB. La comparación del panel no recupera los campos virtuales de EFI, el relleno original ni la secuencia de instrucciones ejecutada en la placa.

### PLACE en el CPH2205

**25 de diciembre de 2026, placa física.** El OPPO ejecutó [PLACE](#posición-del-kernel-y-memoria-retenida-con-place) con el firmware de AUDIT v2. La [transcripción](../evidence/linux-place-cph2205-2026-12-25.txt) se conserva junto al [informe y las huellas de los archivos](../evidence/linux-place-cph2205-2026-12-25.json). Se compara con el caso `last` de [QEMU](../evidence/ram-place-2026-12-25.json) porque ambos presentaron dos reservas de código del cargador. La prueba física no registró el orden del directorio de la tarjeta.

| Medición | OPPO | QEMU, `last` |
| --- | ---: | ---: |
| Inicio de la reserva PE | `0x19adef000` | `0x19adef000` |
| Base PE calculada por alineación | `0x19adf0000` | `0x19adf0000` |
| Código de Linux y segunda reserva | `0x1a3a00000` | `0x1a3a00000` |
| Datos de Linux | `0x1a5a40000` | `0x1a5a40000` |
| Primer descriptor | `0x1bfffa040` | `0x1bfffa040` |
| KiB convencionales antes del barrido | 3 791 312 | 3 791 316 |
| KiB convencionales antes de iniciar la imagen | 4 166 720 | 4 166 720 |
| KiB gestionados por Linux | **4 024 252** | **4 024 252** |

El código que Linux identifica en `/proc/iomem` empieza en la segunda reserva. El OPPO gestionó 1 421 288 KiB por debajo de 4 GiB y 2 602 964 KiB por encima. Coinciden con [BANK](#memoria-de-linux-bajo-carga-con-bank) los 62 784 KiB gestionados en `GAP` y con la simulación los 0 KiB gestionados en la primera reserva PE, los 3 136 KiB de `INIT` y el reparto de los 196 572 KiB retenidos. La diferencia de una página en `PRE` ya no se ve en `END`. No se habilitó RAM adicional.

De 101 descriptores, 82 coinciden con la primera referencia y 95 con la segunda. Frente a esta última, 91 ocupan la misma posición, cuatro cambian de posición y seis por lado quedan sin pareja. La máscara `0x218` limita las diferencias a código y datos de servicios de arranque (3 y 4) y memoria ACPI recuperable (9). La primera entrada sin pareja, la 53, es de tipo 4 y comienza en `0x19fc00000`. Ocupa 4 KiB en el OPPO y 12 KiB en QEMU. La pantalla no da los límites de las otras cinco. Los CRC de los campos reconstruidos son `E37CBAA8` y `6C84CD82` respectivamente.

Se mantuvieron las reservas y el barrido de 730 900 KiB. Fastboot confirmó la escritura del recovery original F.72. Se comprobó el arranque de ColorOS con un 98 % de batería, la retirada de los dos archivos de prueba y la misma huella del cargador de la microSD. No hubo lectura independiente de la partición restaurada.

### Por qué cambia una página antes del barrido

**25 de diciembre de 2026, QEMU.** En [ocho arranques de PLACE](../evidence/ram-intids-2026-12-25.json), una combinación reprodujo las **doce filas de la foto del OPPO**. Linux gestionó **4 024 252 KiB** en los ocho. La prueba identifica dos cambios que se compensan en el contador `END` del simulador. [Reproducción](BUILD.md#comparación-de-place-con-288-y-512-identificadores)

El [laboratorio 28 en la placa](../evidence/acpi-gic-profile-lab-28-validation.json) había leído `GICD_TYPER = 0x0079040f`. Los cinco bits bajos dan 512 identificadores estándar mediante `32 × (15 + 1)`. [QEMU virt](https://github.com/qemu/qemu/blob/v10.0.13/hw/arm/virt.c#L749-L759) suma los 32 privados a los 256 periféricos. El segundo ejecutable usa 480 periféricos. La VM devuelve `0x037a0008` y `0x037a000f` respectivamente. Los demás campos del distribuidor virtual conservan su propio valor.

1. **Antes del barrido.** [ArmGicDxe](https://github.com/tianocore/edk2/blob/b03a21a63e3bd001f52c527e5a57feddb53a690b/ArmPkg/Drivers/ArmGicDxe/GicV3/ArmGicV3Dxe.c#L299-L318) consulta el distribuidor y [reserva la tabla de manejadores](https://github.com/tianocore/edk2/blob/b03a21a63e3bd001f52c527e5a57feddb53a690b/ArmPkg/Drivers/ArmGicDxe/GicV3/ArmGicV3Dxe.c#L882-L900). El observador registró peticiones de 2 304 y 4 096 bytes, ocho por identificador. [El asignador de DXE añade sus metadatos](https://github.com/tianocore/edk2/blob/b03a21a63e3bd001f52c527e5a57feddb53a690b/MdeModulePkg/Core/Dxe/Mem/Pool.c#L397-L437). La conversión a datos de servicios de arranque abarcó una página y dos respectivamente. Los punteros devueltos estaban a 24 bytes del inicio de cada reserva.
2. **Antes de cargar la imagen.** De los mismos 27 archivos vacíos, 16 o 27 preceden a `EFI`. Solo cambia el sector 512 del volumen FAT16 sintético. Con 16 nombres anteriores queda una página convencional más desde `pre_load`. El efecto persiste hasta `StartImage`.

| Identificadores | Nombres antes de EFI | `PRE` (KiB) | Antes de `LoadImage` (KiB) | `END` (KiB) | Entradas EFI | Segunda copia | CRC de PLACE |
| ---: | ---: | ---: | ---: | ---: | ---: | :---: | --- |
| 288 | 16 | 3 791 316 | 3 791 216 | 4 166 724 | 96 | No | `A892FF68` |
| 288 | 27 | 3 791 316 | 3 791 212 | 4 166 720 | 101 | Sí | `6C84CD82` |
| **512** | **16** | **3 791 312** | **3 791 212** | **4 166 720** | **101** | **Sí** | **`E37CBAA8`** |
| 512 | 27 | 3 791 312 | 3 791 208 | 4 166 716 | 101 | Sí | `1B03A438` |

**Intervalos de la simulación.** Al pasar de `288-27` a `512-16`, cuatro filas idénticas pasan de las posiciones 57–60 a las 55–58. Otras 91 conservan su posición. Los seis intervalos sin pareja de la nueva referencia son los siguientes, con fin exclusivo.

| Fila | Tipo | Inicio | Fin | KiB |
| ---: | --- | --- | --- | ---: |
| 53 | Datos de arranque | `0x19fc00000` | `0x19fc01000` | 4 |
| 54 | Código de arranque | `0x19fc01000` | `0x19fc50000` | 316 |
| 59 | Datos de arranque | `0x19fd06000` | `0x19fd07000` | 4 |
| 60 | ACPI recuperable, RSDP | `0x19fd07000` | `0x19fd08000` | 4 |
| 61 | Datos de arranque | `0x19fd08000` | `0x19fd0f000` | 28 |
| 62 | Código de arranque | `0x19fd0f000` | `0x19fd1b000` | 48 |

Los 7 111 intervalos terminales de las tablas de traducción de DXE conservan límites y atributos de memoria. En 20 páginas cambian los permisos, dentro de regiones de código de arranque de al menos una de las dos configuraciones. Se conserva el total por tamaño, tipo y permisos. En cada arranque instrumentado las diez lecturas de las tablas coincidieron y no se observó ninguna escritura de CPU en ellas durante el seguimiento.

**Límite de la comparación.** La [foto física](#place-en-el-cph2205) solo identifica la fila 53 de las seis. El simulador obtuvo sus intervalos de la traza de EFI antes de cotejar el CRC. La coincidencia del panel no identifica el orden real de la microSD ni demuestra por sí sola la igualdad de cada descriptor de la placa.

### El mapa de EFI y las páginas de Linux con MATCH

**25 de diciembre de 2026, QEMU.** En [ocho arranques](../evidence/ram-match-2026-12-25.json), el initrd comparó los descriptores de EFI con la simulación [`512-16` de PLACE](#por-qué-cambia-una-página-antes-del-barrido). Para cada entrada comprobó tipo, inicio físico, fin exclusivo y atributos. `EQ` cuenta coincidencias en cualquier posición y `ORD` las que mantienen el orden. El CRC corresponde a las filas físicas reconstruidas, con campos virtuales a cero. En cada par, las doce líneas coincidieron con y sin observador. TCG verificó los intervalos del arranque instrumentado. [Reproducción](BUILD.md#comparación-de-efi-y-linux-página-por-página-con-match)

| Identificadores y nombres anteriores a EFI | Bytes del initrd | Entradas | EQ | ORD | CRC | KiB de initrd devueltos | KiB retenidos fuera de las reservas | MemTotal en KiB |
| --- | ---: | ---: | ---: | ---: | --- | ---: | ---: | ---: |
| 288 y 16 | 352 256 | 96 | 84 | 47 | `A892FF68` | 344 | 0 | 4 024 256 |
| 288 y 27 | 352 256 | 101 | 95 | 91 | `6C84CD82` | 344 | 0 | 4 024 256 |
| 512 y 16 | 352 255 | 101 | 101 | 101 | `E37CBAA8` | 340 | 4 | 4 024 252 |
| 512 y 16 | 352 256 | 101 | 101 | 101 | `E37CBAA8` | 344 | 0 | 4 024 256 |

En las dos últimas filas solo cambia la longitud de `INITRD.GZ` en su entrada de directorio. Los sectores de datos, las dos FAT y el archivo descomprimido se conservan. EFI reserva 384 KiB para el initrd en ambos casos. [Linux 6.12.117](https://github.com/gregkh/linux/blob/v6.12.117/init/initramfs.c#L606-L617) quita de `memblock` la reserva redondeada hacia fuera y después [devuelve al asignador las páginas completas](https://github.com/gregkh/linux/blob/v6.12.117/mm/page_alloc.c#L5551-L5578). Incluir el último cero permite devolver una página más por encima de 4 GiB. Los dos arranques conservan los 1 421 288 KiB gestionados por debajo de 4 GiB.

El [lector de Linux](../scripts/qemu-hardware/linux-match.h) monta `debugfs` en modo de solo lectura. Compara los [intervalos de memoria y reservas](https://github.com/gregkh/linux/blob/v6.12.117/mm/memblock.c#L2251-L2298), cuyos extremos son inclusivos, con `kpageflags` y EFI para **1 572 864 números de página**. Solo consulta metadatos. Dos reservas parciales que tocan la misma página cuentan una vez.

- `NORMAL` suma 4 220 836 KiB, incluidos 12 KiB de ACPI retenidos. `NOMAP` suma 139 532 KiB, de los que 137 420 son fijos y 2 112 corresponden a servicios de ejecución.
- Fuera de ambos grupos quedan 10 064 KiB marcados como reservados y 1 921 024 KiB con `KPF_NOPAGE`. Los cuatro grupos suman 6 GiB. Una página sin representación en Linux puede pertenecer a otro dispositivo.
- `RSV` cubre 262 116 KiB dentro de `NORMAL`. Incluye los 65 536 KiB de [CMA](https://github.com/gregkh/linux/blob/v6.12.117/mm/cma.c#L345) en `0xfc000000`, que Linux gestiona, y los 65 536 KiB de [SWIOTLB](https://github.com/gregkh/linux/blob/v6.12.117/kernel/dma/swiotlb.c#L221) en `0xf8000000`, que siguen retenidos. Se cumple `MemTotal = NORMAL - RSV + CMA - MISS`. El initrd alineado deja `MISS` a cero.

Los 4 KiB adicionales proceden de una página que ya pertenecía a Linux. Se conservan las reservas de hardware y el barrido de 730 900 KiB de AUDIT v2.

### Páginas que coinciden por dirección

**25 de diciembre de 2026, PC.** Dos sistemas pueden presentar el mismo `MemTotal` y usar direcciones distintas. En [cuatro arranques adicionales de MATCH](../evidence/ram-regions-2026-12-25.json) un observador de TCG leyó los límites que aceptó `init` de los dos archivos de `memblock` y tres bits de estado por cada una de las 1 572 864 páginas por arranque. Los doce renglones de cada panel y los accesos al medio coincidieron con sus controles. El [verificador](../scripts/ram_region_checks.py) reconstruye las clases a partir de EFI, las reservas en bytes y el tamaño del initrd y contrasta sus huellas con las observadas. [Reproducción](BUILD.md#páginas-por-dirección-en-match)

En Linux 6.12.117, [`kpageflags`](https://github.com/gregkh/linux/blob/v6.12.117/fs/proc/page.c#L224-L236) pide una página en línea para cada dirección. La [búsqueda](https://github.com/gregkh/linux/blob/v6.12.117/mm/memory_hotplug.c#L320-L343) comprueba la sección y, con [`SPARSEMEM_VMEMMAP`](https://github.com/gregkh/linux/blob/v6.12.117/include/linux/mmzone.h#L1864-L1871), la [subsección de 2 MiB](https://github.com/gregkh/linux/blob/v6.12.117/include/linux/mmzone.h#L1673-L1683). Cuando la búsqueda no devuelve una página, [Linux emite `KPF_NOPAGE`](https://github.com/gregkh/linux/blob/v6.12.117/fs/proc/page.c#L111-L116). El [código de inicialización](https://github.com/gregkh/linux/blob/v6.12.117/mm/mm_init.c#L778-L792) puede marcar páginas de huecos como reservadas.

En los cuatro controles, redondear hacia fuera los intervalos presentes a 2 MiB y quitarles las páginas presentes reprodujo exactamente los **nueve bordes reservados**. Suman 10 064 KiB por debajo de 4 GiB. Fuera de esas subsecciones quedaron 1 921 024 KiB con `KPF_NOPAGE`. La marca de reserva, por sí sola, no dice qué dispositivo usa una dirección.

| Comparación entre simulaciones | KiB que dejan de estar gestionados | KiB que pasan a estar gestionados | Cambio neto en KiB |
| --- | ---: | ---: | ---: |
| `288-16` a `288-27`, con reubicación del kernel | 45 124 | 45 124 | 0 |
| `288-27` a `512-16`, con reubicación del RSDP | 4 | 4 | 0 |
| `512-16` con un byte menos a `512-16` completo | 0 | 4 | +4 |

El RSDP pasó de `0x19fc03000` a `0x19fd07000`. Los cuatro arranques presentaron 268 400 645 bytes reservados. Al contar una vez cada página tocada, se sumaron 6 139 bytes de redondeo. Los dos casos `512-16` conservaron **los mismos 26 intervalos reservados**, incluidos los extremos parciales. La única página que cambió de estado al completar el initrd fue `[0x1bffe5000, 0x1bffe6000)`.

#### Contraste con el recovery de fábrica

El cruce usa las direcciones del [recovery F.72 reconstruido en la PC](#páginas-gestionadas-por-el-recovery-de-fábrica) y de la simulación `512-16` con el initrd alineado. Las cifras son KiB gestionados en cada lado de la dirección física de 4 GiB.

| Direcciones gestionadas | Por debajo de 4 GiB | Desde 4 GiB | Total |
| --- | ---: | ---: | ---: |
| Por ambos | 1 377 556 | 2 537 420 | 3 914 976 |
| Solo por el recovery | 1 551 468 | 489 796 | 2 041 264 |
| Solo por la simulación | 43 732 | 65 548 | 109 280 |

La diferencia neta es de **1 931 984 KiB**. De los 2 041 264 KiB que gestiona solo el recovery, la simulación deja fuera 1 895 532 KiB. De los restantes, 145 412 KiB están retenidos en el grupo normal y 320 KiB en `NOMAP`. En sentido contrario, los 109 280 KiB que gestiona solo la simulación estaban retenidos en el recovery. La intersección entre páginas retiradas del mapa por el recovery y páginas gestionadas por la simulación es vacía.

El cruce compara dos arranques diferentes. No localiza las páginas de ColorOS, no demuestra la inactividad de dispositivos y no amplía la RAM disponible en la placa.

### MATCH en el CPH2205

**25 de diciembre de 2026, teléfono.** Los [doce renglones fotografiados](../evidence/linux-match-cph2205-2026-12-25.txt) coinciden con uno de los cuatro controles de MATCH, `512-16` con el initrd de 352 256 bytes. En el OPPO, el comparador verificó el tipo, el intervalo físico y los atributos de cada uno de los **101 descriptores de EFI en su posición original**. Marcó `EQ 101 ORD 101`, `DIFF 0`, `MASK 000` y `CRC E37CBAA8`. El CRC resume los campos físicos reconstruidos. La comparación se hizo entrada por entrada y excluyó las direcciones virtuales.

| Medida en KiB | [PLACE](#place-en-el-cph2205) | [MATCH](../evidence/linux-match-cph2205-2026-12-25.json) | Cambio |
| --- | ---: | ---: | ---: |
| Convencional antes del barrido DXE | 3 791 312 | 3 791 312 | 0 |
| Convencional antes de `StartImage` | 4 166 720 | 4 166 720 | 0 |
| Gestionada por debajo de 4 GiB | 1 421 288 | 1 421 288 | 0 |
| Gestionada desde 4 GiB | 2 602 964 | 2 602 968 | +4 |
| `MemTotal` | 4 024 252 | **4 024 256** | **+4** |

Con las 101 coincidencias se puede reconstruir la suma por tipo del mapa aceptado por Linux. Los 44 descriptores de tipo 7 contienen **4 126 380 KiB** convencionales, 40 340 KiB menos que en `END`. Los tipos 1 a 4 añaden 94 444 KiB de código y datos del cargador y los servicios de arranque. Las cantidades por tipo coinciden con las de [BANK](#bank-en-el-cph2205).

Linux devolvió los 344 KiB del initrd y marcó `MISS 0`. La cuenta del teléfono cierra en `4 220 836 − 262 116 + 65 536 − 0 = 4 024 256 KiB`. Faltan **1 721 840 KiB** para la referencia de ColorOS. De ellos, 1 525 272 KiB separan la referencia de los 4 220 824 KiB de EFI general y 196 568 KiB separan EFI general de `MemTotal`.

Las dos pruebas físicas usaron el mismo firmware y kernel con initrd distintos. Solo [la pareja simulada](#el-mapa-de-efi-y-las-páginas-de-linux-con-match) aisló el efecto de un byte. La foto acredita la comparación y los contadores. El orden del directorio de la tarjeta y la dirección exacta de la página recuperada en el teléfono quedan sin medir. Se mantuvieron las exclusiones de SSPM, SSMR y conectividad.

Fastboot confirmó la escritura del recovery original F.72. Se verificó el arranque de Android, se retiraron los dos archivos temporales y se comprobó la huella del cargador de la microSD. No se leyó de vuelta la partición.

### Auditoría de SLOT entre DXE y Linux

**24 de diciembre de 2026, compilación y QEMU.** Se conservó el mapa físico de [SLOT](#espacio-de-la-imagen-medido-en-el-cph2205). La primera ejecución física de [AUDIT v2](#audit-v2-en-el-cph2205) se hizo al día siguiente. [Informe de la simulación](../evidence/linux-ram-audit-2026-12-24.json) y [reproducción](BUILD.md#auditoría-de-slot-entre-dxe-y-linux).

1. Antes de probar la memoria se cotejaron 64 recursos HOB, 34 asignaciones, 169 intervalos GCD iniciales y el mapa EFI. Se comprobó la traducción de lectura de 1 572 864 páginas con `AT`. La consulta no lee el contenido de las páginas. Se exigió una traducción apropiada para la RAM, el registro y el framebuffer, y un fallo de traducción para las demás exclusiones.
2. Se repitió el cotejo de HOB, GCD y EFI después de los dos patrones sobre 730 900 KiB, tras publicar ACPI, antes de `LoadImage` y después de liberar los cinco intervalos retenidos, justo antes de `StartImage`. En el último paso se volvieron a comprobar todas las traducciones. Los 413 460 KiB retenidos pasaron de `EfiLoaderData` a memoria convencional. Los 64 MiB del medio virtual siguieron ocupados. Las cantidades convencionales de la PC dependen de ese medio.
3. DXE entregó a Linux la ubicación del RSDP, las siete regiones de runtime y los contadores de control. El inicio mínimo contrastó los intervalos recibidos con el mapa final, incluso cuando hay descriptores divididos. En la simulación se observaron 1 152 KiB de código y 960 KiB de datos de runtime. Los 98 descriptores de 48 bytes ocuparon 4 704 bytes desde un desplazamiento de 64 bytes, dentro de dos páginas del extremo alto. Estos 8 KiB y los 4 KiB del RSDP explican los 12 KiB de ACPI.
4. Se obtuvieron 4 220 824 KiB de EFI general y 4 024 252 KiB de `MemTotal`. Frente a la foto de SLOT, la reserva inicial y la liberación del `initrd` subieron 4 KiB cada una. Se verificó la igualdad `4 360 368 − 339 588 + 336 + 3 136 = 4 024 252`. Dos arranques de AUDIT dieron el mismo informe. QEMU empleó un solo procesador en línea en Linux.

**Pruebas de fallo.** En la PC se inyectaron errores en los cinco pasos y en la entrega del informe. BDS y el cargador impidieron iniciar Linux y descargaron la aplicación si ya estaba cargada. El comprobador rechazó 1 124 alteraciones de la entrada sintética en cada combinación de modelo nativo o virtual y prueba local o ARM64 emulada. Con la traza de SLOT fueron 1 660 por combinación. Los fallos de orden invalidan la secuencia. La comprobación de runtime y ACPI exige coincidencia de intervalos, además de la suma de bytes.

**Compilación nativa histórica v1.** El SHA-256 de AUDIT fue `a022f4279afee65bd864e6340eeec2ce903ae5c5dcb2d3c370a87a6321ccb5ac`. SEC usó como máximo estimado 13 600 de 16 384 bytes de pila. La recompilación ordinaria de SLOT mantuvo su huella original. Se usó [AUDIT v2](#nombre-del-firmware-durante-el-arranque-de-linux) en la [prueba posterior del CPH2205](#audit-v2-en-el-cph2205). Esta prueba no amplía las zonas autorizadas ni demuestra aislamiento de DMA.

### Accesos de datos observados en QEMU

**24 de diciembre de 2026, sólo PC.** Un [observador de TCG](../scripts/qemu-hardware/ram-watch.c) siguió las lecturas y escrituras explícitas que QEMU notificó desde el inicio del invitado hasta el quinto mapa EFI, antes de `StartImage`. El firmware virtual, el FDT de control, Linux y el initrd conservan las huellas del ensayo AUDIT. La [serie de referencia](../evidence/ram-watch-2026-12-24.json) consta de un arranque válido y 128 con datos de entrega incompatibles. La [repetición con AUDIT v2](../evidence/ram-watch-v2-2026-12-24.json) conserva los resultados de los 129 casos.

En el control, las 182 725 páginas de las 31 franjas y los cinco intervalos retenidos recibieron dos pasadas. Cada una escribió y luego leyó **93 555 200 palabras de 64 bits**. El observador comprobó los valores a partir de la dirección física y el orden de las operaciones de cada página. Exigió completar cada pasada en todos los intervalos antes de la siguiente y rechazó transacciones adicionales en esas páginas. Entre los mapas cuarto y quinto se verificaron otras **52 922 880 palabras** sobre los 413 460 KiB retenidos. Linux reprodujo las doce filas de AUDIT con 4 024 252 KiB utilizables.

| Superficie del invitado | Observación del control hasta el quinto mapa |
| --- | --- |
| 2 032 280 KiB excluidos de las traducciones de datos | Sin accesos observados |
| Registros de arranque y página inicial del ramdisk | Sin accesos observados |
| Disco FAT sintético en RAM | Lecturas en páginas que suman 37 032 KiB, sin escrituras |
| Pantalla virtual | Escrituras en los 10 200 KiB de la superficie visible |

En las pruebas de rechazo se alteró por separado un bit en cada byte de `atag,boot` (16), `atag,mdinfo` (12) y las dos copias de `ccci,modem_info_v2` (96). Se ensayaron además el modo 0 y tres combinaciones de los [campos conocidos de CCCI](#memoria-del-módem-en-dos-modos-de-arranque). En los **128 casos** hubo una lectura que abarcó el primer byte modificado y un reinicio solicitado por el invitado. Las páginas con lecturas sumaron 28 KiB de la imagen y 16 KiB del FDT. Las escrituras se limitaron a páginas de la imagen que suman 16 KiB. Ningún caso alcanzó el marcador de BDS ni el barrido.

**Cómo interpretar los datos.** El tamaño de las páginas visitadas cuenta una sola vez cada página por dirección de transferencia. La observación no incluye la búsqueda de instrucciones, recorridos implícitos de las tablas, operaciones que QEMU no notifica ni DMA. La ausencia de accesos en la simulación no demuestra aislamiento de los periféricos del teléfono. [Reproducción en PC](BUILD.md#accesos-de-audit-en-qemu)

### Cambios después de LoadImage

**24 de diciembre de 2026, sólo QEMU.** Se añadió a una copia virtual de AUDIT una escritura de la CPU entre la carga de Linux y la última verificación de los cinco intervalos retenidos. El [control sin cambio](../evidence/ram-late-2026-12-24.json) releyó 52 922 880 palabras de 64 bits y arrancó Linux con 4 024 252 KiB útiles. En otros diez arranques se invirtió un solo bit de la primera o la última palabra de cada intervalo. El [observador](../scripts/ram_watch_checks.py) contrastó el recuento de palabras correctas con la posición de la palabra alterada.

Los diez casos terminaron con `pin changed`, descarga correcta de la imagen hija y reinicio solicitado por el invitado. En cada mapa posterior a la descarga seguían retenidos los **413 460 KiB**. En el último extremo se verificaron 52 922 879 palabras correctas antes de detectar el cambio. La prueba reproduce un cambio puntual en RAM virtual. La [segunda serie con AUDIT v2](../evidence/ram-late-v2-2026-12-24.json) obtuvo los mismos diez rechazos, descargas y recuentos de palabras. No representa una transferencia DMA ni cubre cambios posteriores a la última lectura. [Reproducción](BUILD.md#comprobación-final-de-los-cinco-intervalos)

### Tablas de traducción en EL1 y EL2

**24 de diciembre de 2026, QEMU con AUDIT v2.** En el OPPO se observó la entrada en EL1. Para contrastarla con la entrada en EL2 del simulador, se probaron ambos niveles sobre el mismo archivo de firmware de `virt`. Los dos arranques produjeron la misma traza UART, las doce filas de Linux y 4 024 252 KiB en `MemTotal`. [Registro agregado](../evidence/ram-tables-2026-12-24.json) · [Reproducción](BUILD.md#tablas-de-traducción-en-el1-y-el2)

Entre el primer `BEGIN` y el quinto `END` se copiaron diez veces las tablas por arranque. El espacio virtual de 40 bits se reconstruyó a partir del registro de control, la raíz activa y los descriptores físicos de cuatro niveles. Las 25 páginas de tablas se repartieron en 1, 1, 5 y 18 por nivel. EFI mantuvo las 22 bajas y las 3 altas como datos de los servicios de arranque. Las 22 bajas figuraban además en los HOB de asignación. El observador de TCG registró 205 626 227 escrituras a RAM en EL1 y 205 625 207 en EL2. Ninguna afectó a esas páginas durante la ventana observada.

| Destino en la máquina virtual | KiB | Comprobación |
|---|---:|---|
| Sistema y dos registros de diagnóstico | 4 223 464 | Caché de escritura diferida, incluidos 516 KiB de registros |
| Pantalla | 35 712 | Memoria normal sin caché |
| DRAM excluida | 2 032 280 | Sin traducción, incluidos los 400 MiB de SSMR |
| GIC y UART virtuales, fuera de DRAM | 2 116 | Memoria de dispositivo |

Se contaron dos bloques de 1 GiB, 1 045 bloques de 2 MiB y 5 995 páginas de 4 KiB. Los [bits de ejecución de ARM64](https://github.com/tianocore/edk2/blob/b03a21a63e3bd001f52c527e5a57feddb53a690b/MdePkg/Include/AArch64/AArch64Mmu.h) difieren entre EL1 y EL2. Una vez interpretados, las 7 042 entradas terminales coincidieron en dirección, longitud, tipo de memoria, escritura y restricción de ejecución. No se detectaron direcciones alternativas ni mapeos adicionales. Las consultas `AT` y la reconstrucción desde las tablas cubrieron los mismos intervalos dentro de DRAM.

Esta ventana termina antes de `StartImage`. No mide la actividad de otros procesadores, transferencias DMA ni la MMU del teléfono. El cambio de nivel en QEMU no reproduce el estado completo que deja LK en el CPH2205.

### Entrega del mapa de EFI a Linux

**24 de diciembre de 2026, QEMU con AUDIT v2.** El [registro de los dos arranques](../evidence/ram-exit-2026-12-24.json) coincide en EL1 y EL2. La observación empieza en la entrada de Linux como aplicación EFI. Usa el quinto control de DXE como punto de partida y termina cuando el invitado solicita el reinicio. [Reproducción](BUILD.md#entrega-del-mapa-de-efi-a-linux)

| Punto de observación | Descriptores | Memoria convencional en KiB |
|---|---:|---:|
| Antes de `StartImage` | 91 | 4 101 268 |
| Primera copia de `GetMemoryMap` | 92 | 4 101 256 |
| Última copia aceptada | 98 | 4 060 924 |

Cada copia estuvo precedida por una consulta de tamaño. El [cargador de Linux](https://github.com/torvalds/linux/blob/v6.12/drivers/firmware/efi/libstub/mem.c) obtuvo 4 416 y 4 704 bytes de descriptores. Las claves eran distintas. [`ExitBootServices`](https://uefi.org/specs/UEFI/2.11/07_Services_Boot_Services.html) recibió la última clave con el identificador de la imagen y devolvió éxito al primer intento. En la copia final solo cambiaron las direcciones virtuales de las siete regiones de ejecución, que quedaron iguales a las físicas. Esos bytes se conservaron al retorno y al llegar a `primary_entry`. Tanto el registro de configuración de Linux como [el árbol que recibe en `x0`](https://github.com/torvalds/linux/blob/v6.12/drivers/firmware/efi/libstub/fdt.c) apuntaron al mismo mapa. También coincidió la huella de los 345 594 bytes del archivo de inicio.

El descenso de 40 344 KiB de memoria convencional se reparte así.

| Nuevo uso | KiB |
|---|---:|
| Segunda copia de Linux como código del cargador | 37 888 |
| Espacio del árbol, archivo de inicio redondeado y página de configuración | 2 048 + 384 + 4 |
| Datos de los servicios de arranque | 12 |
| Mapa de EFI conservado en memoria recuperable de ACPI | 8 |

Solo los últimos 8 KiB salieron de la suma de memoria general de EFI. Los 4 KiB de ACPI originales ya estaban separados. El resultado fue 4 220 824 KiB en EFI y 4 024 252 KiB en `MemTotal`. La [tabla de atributos](https://uefi.org/specs/UEFI/2.10/04_EFI_System_Table.html) describió los 2 112 KiB de ejecución en 20 entradas. Los punteros de los 14 servicios cayeron en los 256 KiB marcados como código ejecutable. Esta comprobación cubre su ubicación y permisos declarados. Probar su funcionamiento requiere llamadas específicas.

A partir de `primary_entry`, TCG registró lecturas de la CPU del tipo, inicio físico, número de páginas y atributos de los 98 descriptores, además de las siete direcciones virtuales de ejecución. Se leyeron 2 812 bytes distintos del mapa, 816 de la tabla de atributos y 44 de la tabla del sistema. No se observaron escrituras de CPU sobre esos tres objetos hasta el reinicio. La traza corresponde a la máquina virtual y no mide accesos DMA ni el traspaso físico en el OPPO.

### Nombre del firmware durante el arranque de Linux

**24 de diciembre de 2026, PC y QEMU.** Al prolongar la observación más allá del quinto mapa EFI apareció una lectura de 16 bits en la dirección física cero. En la versión anterior nuestro BDS dejaba vacíos `FirmwareVendor` y `FirmwareRevision` de la tabla del sistema. El [núcleo DXE de la dependencia](https://github.com/tianocore/edk2/blob/b03a21a63e3bd001f52c527e5a57feddb53a690b/MdeModulePkg/Core/Dxe/DxeMain/DxeMain.c#L131) parte de estos campos sin completar. [Linux 6.12](https://github.com/torvalds/linux/blob/v6.12/drivers/firmware/efi/efi-init.c#L106) pasa la dirección al [lector de cabecera](https://github.com/torvalds/linux/blob/v6.12/drivers/firmware/efi/efi.c#L776-L814), que solicita una ventana de 200 bytes y lee caracteres de dos bytes hasta encontrar el terminador.

El [BDS del proyecto](../OppoReno5LitePkg/Drivers/OppoBdsDxe/OppoBdsDxe.c) publica `CPH2205 EDK2 Project` como nombre del proyecto y 1 como revisión propia. La cadena permanece en datos de runtime, con el espacio restante a cero. Se recalcula el CRC de la tabla al publicar esos campos y al configurar la consola. Ante un fallo al publicar se revierten los campos, se devuelve el bloque y se interrumpe el arranque. AUDIT v2 comprueba en las cinco etapas el puntero, la cobertura de los 200 bytes en datos de runtime, el contenido, la revisión y el CRC. [Definición de la tabla UEFI](https://uefi.org/specs/UEFI/2.10/04_EFI_System_Table.html#efi-system-table)

| Observación después del quinto mapa | AUDIT v1 | AUDIT v2 |
| --- | ---: | ---: |
| Primera dirección física leída en el bucle del nombre | `0x0` | `0x1bf03f198` |
| Unidades de 16 bits, incluido el cero final | 1 | 21 |
| Accesos de datos notificados en la dirección física cero | 1 | 0 |
| `MemTotal` en KiB | 4 024 252 | 4 024 252 |

En la [comparación de dos arranques](../evidence/ram-vendor-2026-12-24.json), el [observador](../scripts/qemu-hardware/ram-linux-watch.c) reconoció la instrucción `LDRH` del lector por su código `0x78627801` y los 21 bits bajos del desplazamiento `0x1da1f5c` en la imagen de Linux verificada. Contrastó direcciones consecutivas y el valor de cada carácter leído hasta el terminador. El [verificador](../scripts/run_ram_vendor.py) cotejó la dirección con los cinco mapas. Se conservan las doce filas y las cinco capturas contables de [AUDIT](../evidence/linux-ram-audit-v2-2026-12-24.json).

Las páginas con accesos de datos después del quinto mapa varían entre arranques. En v2 se observaron escrituras en 38 420 KiB de la franja de 96 MiB y 11 584 KiB del extremo alto. No se observaron en esta fase accesos a los 36 MiB de SLOT. El alcance está limitado a las operaciones de datos que TCG notifica hasta el reinicio del invitado. La placa queda fuera de esta medición. No se ha verificado el cambio a direcciones virtuales de los servicios runtime en el teléfono.

**Compilación nativa v2 del 24 de diciembre, [probada en el OPPO el 25](#audit-v2-en-el-cph2205).** El SHA-256 del FD fue `3f92476a986b54d7e608ad106da15bffbde80e1d8993f9d8dfc422046167010d`. La cota estática de pila de SEC sigue en 13 600 de 16 384 bytes. El inspector rechazó el FD nativo anterior y las tres imágenes virtuales. Las pruebas del BDS rechazaron cambios en cada uno de los 200 bytes del nombre y su relleno. [Reproducción y control histórico](BUILD.md#nombre-del-firmware-en-qemu)

### Comparación del firmware en 149 arranques

**24 de diciembre de 2026, QEMU.** Se repitieron los arranques con el [nombre de firmware corregido](#nombre-del-firmware-durante-el-arranque-de-linux). Se compararon [tres perfiles](../evidence/linux-ram-virt-2026-12-24.json), [cinco controles de páginas](../evidence/linux-ram-pages-2026-12-24.json), [un AUDIT completo](../evidence/linux-ram-audit-v2-2026-12-24.json), [129 ensayos de entrega](../evidence/ram-watch-v2-2026-12-24.json) y [once pruebas posteriores a la carga](../evidence/ram-late-v2-2026-12-24.json). La cuenta incluye las detenciones esperadas al introducir errores. No son 149 inicios de Linux.

El [registro de cambios](../evidence/ram-replays-v2-2026-12-24.json) contiene seis pares de huellas de firmware virtual y las huellas de los cinco informes de v2. El [comparador](../scripts/verify_ram_replays.py) sólo admite cambios en `qemu_only_fd` y exige que cada binario repetido tenga siempre la misma huella. Los ocho primeros informes individuales se pueden reconstruir dentro de sus dos documentos sin duplicarlos en el repositorio. Todos los demás campos de los cinco documentos coincidieron, incluidas las cuentas de las páginas, los resultados de los casos rechazados y las huellas de los archivos de arranque. La comparación sólo cubre las mediciones de esos informes. [Reproducción](BUILD.md#comparación-de-los-informes-de-firmware-v1-y-v2)

### Asignación de 3,5 GiB tras el arranque

**24 de diciembre de 2026, solo QEMU.** Linux asignó 3 670 016 KiB anónimos a un [proceso de prueba](../scripts/qemu-hardware/virt-load.c) en tres arranques independientes. El proceso recibió **917 504 páginas físicas distintas** en cada arranque, con memoria baja y alta. Linux eligió las páginas. El programa sólo fijó la dirección virtual. En los tres casos se conservaron las cinco comprobaciones de AUDIT v2 y los 4 024 252 KiB de `MemTotal`. Las huellas del firmware, el árbol sintético, el kernel y el archivo de inicio coincidieron en las tres ejecuciones. Este archivo de inicio es exclusivo de la simulación.

| Cuenta en KiB | [Prueba 1](../evidence/ram-load-1-2026-12-24.json) | [Prueba 2](../evidence/ram-load-2-2026-12-24.json) | [Prueba 3](../evidence/ram-load-3-2026-12-24.json) |
| --- | ---: | ---: | ---: |
| Por debajo de 4 GiB | 1 138 372 | 1 138 368 | 1 138 368 |
| Desde 4 GiB | 2 531 644 | 2 531 648 | 2 531 648 |
| Dentro de SLOT | 36 864 | 36 864 | 36 864 |
| Dentro de los 256 MiB validados del segundo banco | 262 144 | 262 144 | 262 144 |
| Dentro de las 31 franjas | 317 440 | 317 440 | 317 440 |
| Dentro de los 96 MiB altos | 19 752 | 19 752 | 19 752 |
| En los dos extremos de EDGE | 0 | 0 | 0 |
| Listas libres antes de asignar | 4 003 096 | 4 003 000 | 4 002 996 |
| Listas libres diez segundos después de liberar | 4 003 096 | 4 003 000 | 4 002 996 |

Las dos primeras filas suman la asignación. Las cinco siguientes son subconjuntos. La prueba cubrió el **91,20 %** de `MemTotal`. En cada arranque `mincore` contó cero páginas residentes antes de escribir y las 917 504 después de cada pasada. `SwapTotal` permaneció en cero. Tras `munmap`, `mincore` devolvió `ENOMEM` para la ventana liberada.

**Qué se verificó.** Los [bucles AArch64](../scripts/qemu-hardware/virt-load.S) escribieron una palabra de 64 bits derivada de cada dirección virtual, leyeron la ventana completa y repitieron el ciclo con el valor complementario. El [observador de TCG](../scripts/qemu-hardware/ram-load-watch.c) comprobó en cada arranque 939 524 096 escrituras y otras tantas lecturas. Exigió los valores previstos y una correspondencia física estable, sin páginas duplicadas. El [análisis por dirección](../scripts/ram_load_checks.py) cruzó la cobertura con el quinto mapa EFI. Encontró únicamente memoria convencional, del cargador o de los servicios de arranque. Entre esas páginas están los 64 MiB que antes de entregar el control contenían el disco FAT virtual, ya prescindible en Linux. El arranque utiliza un medio en RAM exclusivo de QEMU.

**Por qué cambia `MemFree`.** En la primera prueba quedó 39 980 KiB por debajo del inicio al cabo de diez segundos. Las listas de bloques libres pasaron de 3 993 344 a 3 953 392 KiB y las de la CPU pasaron de 9 752 a 49 704 KiB. Esos dos cambios se compensan exactamente. La diferencia de 28 KiB con la caída de `MemFree` ya estaba en la primera lectura. Se sumaron los bloques por orden de [`buddyinfo`](https://github.com/torvalds/linux/blob/v6.12/mm/vmstat.c#L1437-L1452) y los recuentos por CPU de [`zoneinfo`](https://github.com/torvalds/linux/blob/v6.12/mm/vmstat.c#L1686-L1705). El [contador global](https://github.com/torvalds/linux/blob/v6.12/mm/show_mem.c#L69-L79) se consultó por separado. Las lecturas sucesivas de `procfs` pueden diferir durante una actualización de las listas. El verificador admite una diferencia combinada de hasta 1 MiB para este control.

**Límites.** Se observan las dos instrucciones de acceso del proceso de prueba. Las zonas que el asignador dejó fuera no reciben crédito. Los resultados no miden DMA, otros consumidores, estabilidad prolongada ni el uso de estas páginas por el OPPO. [Reproducción](BUILD.md#asignación-de-35-gib-en-qemu)


### Orden y uso de las páginas en Linux

**24 de diciembre de 2026, dos arranques de QEMU.** La prueba de 3,5 GiB se repitió con un [inicio de diagnóstico](../scripts/qemu-hardware/virt-load-pfns.h) que lee los números de página física (PFN) de su propia ventana virtual. El segundo arranque añadió la traza de reservas de `memblock`. En cada uno, la secuencia de **917 504 PFN** leída de `/proc/self/pagemap` tras cada patrón coincidió posición por posición con la registrada por TCG. Antes de escribir y tras liberar la ventana se observaron cero páginas presentes o intercambiadas en sus direcciones virtuales. [Informe de los dos arranques](../evidence/ram-pfns-2026-12-24.json) y [reproducción](BUILD.md#orden-de-las-páginas-de-un-proceso-en-qemu).

El [comprobador](../scripts/ram_pfn_checks.py) cotejó también los indicadores de las **1 572 864 páginas** del intervalo completo de DRAM virtual. La lectura inicial y las cuatro lecturas alrededor de la carga coincidieron en la clasificación de las páginas reservadas, ausentes y gestionadas. Para la ventana asignada se exigió una asignación exclusiva en `pagemap` y los indicadores de página anónima y mapeada en `kpageflags`. Se usó la [descripción de Linux 6.12](https://docs.kernel.org/6.12/admin-guide/mm/pagemap.html) y la [exportación de indicadores](https://github.com/torvalds/linux/blob/v6.12/fs/proc/page.c#L111-L195). Las consultas son sucesivas.

| Región del barrido de DXE, KiB | Tamaño | Retenidos | Gestionados | Usados por el proceso, control | Usados por el proceso, con traza |
| --- | ---: | ---: | ---: | ---: | ---: |
| SLOT | 36 864 | 0 | 36 864 | 36 864 | 36 864 |
| Tramo de 256 MiB | 262 144 | 0 | 262 144 | 262 144 | 262 144 |
| 31 franjas | 317 440 | 0 | 317 440 | 317 440 | 317 440 |
| Franja alta de 96 MiB | 98 304 | 35 520 | 62 784 | 21 212 | 21 128 |
| Extremo bajo de EDGE | 40 | 0 | 40 | 0 | 0 |
| Extremo alto de EDGE | 16 108 | 15 648 | 460 | 0 | 0 |
| **Total** | **730 900** | **51 168** | **679 732** | **637 660** | **637 576** |

En la franja alta de 96 MiB, el código del kernel ocupó 29 888 KiB, los datos 4 864 KiB y la preparación de SWIOTLB 768 KiB. En el extremo alto de EDGE se contaron 8 236 KiB de tablas de páginas, 6 144 KiB de tablas hash del sistema y 1 088 KiB de asignaciones por CPU. Los otros 180 KiB incluyen 8 KiB de mapa EFI, la página parcial de 4 KiB del archivo de inicio y 168 KiB de asignaciones pequeñas o compartidas. Cada página se cuenta una sola vez.

Los 500 KiB gestionados en los dos extremos quedaron fuera de la asignación del proceso. El efecto neto de EDGE se mide comparando arranques completos, pues al añadir una región pueden trasladarse reservas que antes ocupaban otras páginas. La prueba con datos de proceso comprueba únicamente las direcciones que eligió Linux en cada simulación. Al cabo de diez segundos de la liberación, la diferencia entre las listas libres iniciales y finales fue de 4 KiB en cada arranque. Estos resultados no establecen qué páginas puede usar el teléfono ni demuestran aislamiento de DMA.

### Reutilización de memoria tras la salida de EFI

En [cuatro arranques virtuales](../evidence/ram-reuse-2026-12-24.json) de AUDIT v2, Linux gestiona 1 421 288 KiB por debajo de 4 GiB y 2 602 964 KiB por encima. La suma da los 4 024 252 KiB de `MemTotal`. Para comprobar de dónde vienen, cada ejecución cruza el mapa de la MMU de DXE, la última entrega de EFI, la traza de datos de la CPU y los números de página que usa un proceso de 3,5 GiB. Se repite en EL1 y EL2 con y sin la traza detallada de `memblock`. Coinciden los 98 descriptores entregados al kernel y los que Linux imprime durante cada arranque.

| Tipo al salir de EFI | Total en KiB | Gestionados por Linux en KiB |
| --- | ---: | ---: |
| Código del cargador | 75 840 | 3 136 |
| Datos del cargador | 67 972 | 65 864 |
| Código de servicios de arranque | 8 988 | 8 988 |
| Datos de servicios de arranque | 7 100 | 4 064 |
| Convencional | 4 060 924 | 3 942 200 |
| Suma | 4 220 824 | 4 024 252 |

La primera imagen PE de 37 952 KiB acaba íntegramente dentro de los 79 872 KiB que `memmap_alloc` destina al inventario de páginas. De la copia reubicada de 37 888 KiB quedan 29 888 KiB de código y 4 864 KiB de datos. El kernel devuelve los 3 136 KiB de inicialización. La antigua capacidad del árbol de 2 MiB aparece en las tablas de páginas tempranas (2 044 KiB) y en una página compartida por reservas. Contar de nuevo el tamaño de los archivos como un gasto adicional duplicaría esas páginas.

Linux recupera las 25 páginas de las tablas de traducción de DXE. En los cuatro ensayos el proceso reutiliza las 22 inferiores, los 64 MiB del disco FAT virtual y los 36 MiB de SLOT. En cada ejecución toca páginas correspondientes a 46 descriptores. La asignación concreta depende del estado del kernel. Los datos de un subintervalo ya están incluidos en la fila del tipo de EFI que lo contiene.

Desde `primary_entry` el observador de datos de TCG no registró accesos a los 2 032 280 KiB excluidos, incluidos SSMR y los registros de diagnóstico. La pantalla se controla por separado. La prueba omite las lecturas de instrucciones, los recorridos de tablas del procesador y el DMA. Describe reutilización en QEMU con un procesador Linux activo. La ganancia física atribuida a esta prueba es cero. [Reproducción](BUILD.md#reutilización-de-memoria-tras-la-salida-de-efi)

### Presupuesto de RAM con Linux directo

**24 de diciembre de 2026, simulación en QEMU.** Para medir cuánto cuesta cada geometría, Linux arrancó directamente con un árbol de dispositivo de `virt`, ocho CPU descritas y una en línea. Se mantuvieron las ventanas sin mapeo, las regiones runtime observadas en el ensayo virtual y un coste de 12 KiB para las tablas y el mapa de EFI. Para poder repetir las cinco configuraciones, se situaron esos 12 KiB en páginas comunes a las cinco. Aquí no se ejecutaron LK, EDK2 ni el cargador EFI. [Informe agregado](../evidence/ram-budget-model-2026-12-24.json) · [Reproducción](BUILD.md#presupuesto-de-ram-con-linux-directo)

| Perfil | `MemTotal` físico en KiB | Linux directo en KiB | Aumento sobre el anterior en ambos |
|---|---:|---:|---:|
| TAIL | 3 617 740 | 3 617 672 | — |
| HIGH | 3 713 804 | 3 713 736 | 96 064 KiB |
| RANK | 3 971 340 | 3 971 272 | 257 536 KiB |
| EDGE | 3 987 460 | 3 987 392 | 16 120 KiB |
| SLOT | 4 024 252 | 4 024 184 | 36 792 KiB |

El total de páginas presentes coincidió en los cinco casos. La diferencia observada en `MemTotal` fue de 68 KiB en cada uno. Se dejan las cifras virtuales en bruto, sin extrapolar esa diferencia a una configuración nueva.

| Hipótesis independiente a partir de SLOT | `MemTotal` virtual en KiB | Ganancia virtual en MiB |
|---|---:|---:|
| Dos buffers de LK fuera de la envolvente de 328 KiB | 4 213 936 | 185,30 |
| Conjunto temporal que incluye ambos buffers | 4 237 020 | 207,85 |
| Ocho zonas bajas | 4 575 588 | 538,48 |
| Franja inferior una vez excluidos los huecos fijos | 4 524 352 | 488,45 |
| Treinta prefijos con sus guardas excluidas | 4 200 080 | 171,77 |
| Segundo conjunto CMA de 400 MiB altos | 4 428 888 | 395,22 |
| Todas las zonas candidatas salvo los 30 prefijos, con ambas áreas CMA | 5 705 600 | 1 642,01 |
| Todas las zonas candidatas, incluso los prefijos y sus guardas, con ambas áreas CMA | 5 889 564 | 1 821,66 |

Las filas se solapan y cambia el coste del kernel. Por ejemplo, al habilitar en la simulación los prefijos con guarda sobre SLOT, las tablas de caché de nombres e inodos crecieron de 6 a 12 MiB. Ese aumento coincide con la diferencia de 6 MiB respecto a la [ganancia de 182 040 KiB con AAVMF](../evidence/linux-prefix-qemu-2026-12-15.json). En el escenario combinado que excluye los 30 prefijos aún faltan 40 496 KiB para la referencia de 5 746 096 KiB de ColorOS. Es una comparación con esta configuración de Linux, sin valor de límite general para otro kernel. El diagnóstico de aislamiento del OPPO sigue bloqueando los prefijos. Las demás zonas conservan sus restricciones de propiedad y uso.

**Control de CMA.** En tres arranques negativos, `cma=400M@0x1a6000000` superó el límite de 4 GiB observado en la máquina virtual, Linux rechazó la petición y `CmaTotal` quedó a cero. En sus tres pares positivos se solicitó una zona baja de 64 MiB y se describió otra reutilizable de 400 MiB con `shared-dma-pool`. En los tres casos se contabilizaron 475 136 KiB de CMA y se localizaron los dos intervalos exactos entre las páginas gestionadas. El par sin prefijos dio el mismo `MemTotal` con las dos políticas. En el par sobre SLOT se observaron 6 MiB de diferencia en las tablas de caché y en el par que incluye todos los prefijos se contabilizó una página adicional retenida en el extremo alto. El total de RAM por sí solo no permite reconocer el rechazo. Véanse el [límite de DMA en ARM64](https://github.com/torvalds/linux/blob/v6.12/arch/arm64/mm/init.c#L323-L325), la [validación de la región](https://github.com/torvalds/linux/blob/v6.12/mm/cma.c#L280-L290) y la [inicialización desde el árbol](https://github.com/torvalds/linux/blob/v6.12/kernel/dma/contiguous.c#L427-L466).

### El umbral de 4 GiB en RAM baja

**Referencia física.** [MATCH en el CPH2205](#match-en-el-cph2205) dio 4 024 256 KiB. Para alcanzar 4 194 304 KiB faltan **170 048 KiB**. En las pruebas siguientes las ampliaciones se aplican solo en una máquina virtual. [Resultados por posición](../evidence/ram-low-windows-2026-12-25.json) · [Reproducción](BUILD.md#umbral-de-4-gib-en-ram-baja)

LK marca libres 509 568 KiB en `[0x57380000, 0x76520000)`. Quitamos todas las ubicaciones alineadas posibles de Wi-Fi, CONN y SCP y dejamos fuera el fragmento junto al framebuffer. Quedaron 31 franjas de 10 MiB. La primera empieza en `0x57600000` y la última en `0x75600000`, con 16 MiB entre inicios. Los dos búferes temporales de LK quedan fuera de esta selección. Las 31 franjas ya probadas desde `0xa0600000` son otras.

En QEMU ejecutamos Linux 6.12.117 con una CPU activa y 6 GiB. Se conservaron 64 MiB de CMA y 64 MiB de SWIOTLB. Para cada cantidad probamos todas las selecciones de franjas consecutivas. Las columnas de margen miden la diferencia de `MemTotal` respecto a 4 GiB en cada serie, en KiB.

| Franjas | Posiciones | KiB añadidos | Margen con Linux directo | Margen con EDK2 |
| ---: | ---: | ---: | ---: | ---: |
| 0 | 1 | 0 | −170 120 | −170 048 |
| 17 | 15 | 174 080 | −8 672 a −6 624 | −8 600 a −6 552 |
| 18 | 14 | 184 320 | +1 552 a +3 596 | +1 620 a +3 668 |
| 31 | 1 | 317 440 | +134 412 | Se detuvo antes del barrido |

**Por qué 170 MiB quedaron cortos.** El kernel gestionó todas las páginas añadidas. En las 15 posiciones con 17 franjas retuvo entre 10 584 y 12 632 KiB más por encima de 4 GiB. Con 18 franjas, el coste con EDK2 fue de 10 604 o 12 652 KiB. Los casos de menor coste ocuparon 41 regiones de 128 MiB en total y los de mayor coste ocuparon 42. En Linux directo las tablas de caché de directorios e inodos pasaron de 6 a 12 MiB. Los dos observadores usan diferentes initrd. La diferencia entre las lecturas de las dos series fue de 68 o 72 KiB. Cada margen usa el valor medido en su propio arranque.

**Contraste con los búferes de LK.** Dos controles adicionales completan los 33 arranques directos. Al simular la devolución de 196 280 KiB se alcanzaron 4 213 936 KiB. Al excluir los 73 728 KiB al alcance de Wi-Fi o CONN quedaron 4 140 356 KiB, a 53 948 KiB del umbral.

**Protección en EDK2.** En 30 arranques se conservaron los 730 900 KiB del barrido anterior. Las franjas nuevas se comprobaron mediante los mapas y la clasificación de páginas de Linux. Con las 31 franjas, EFI ya tenía `[0xb4fff000, 0xb5000000)` como `EfiBootServicesData` dentro del barrido anterior. Los dos mapas y el mensaje `high sweep coverage` concuerdan en los 4 KiB ocupados y cero verificados. El invitado reinició sin iniciar Linux.

**Alcance.** Al contemplar [las ubicaciones anteriores a EFI](#solicitudes-que-alcanzan-los-ocho-intervalos-bajos), las nuevas franjas admiten solapamientos con 7 440 inicios posibles de SSPM, 7 922 de ADSP y 21 de SSMR. Son posibilidades independientes. Ninguna página queda libre de las tres por este cálculo. La prueba aporta **0 KiB nuevos al mapa del OPPO**.

### Indicadores de SPM en SEC

**26 de diciembre de 2026 · Preparación en PC.** La pregunta es si hay solicitudes visibles de los coprocesadores entre la entrega de LK y el arranque de los controladores. El [firmware de diagnóstico](../OppoReno5LitePkg/Include/OppoSpmObservation.h) se detiene en SEC. Comprueba el perfil de recovery, las referencias del árbol a SPM y a infraestructura, y el bloque de 509 568 KiB de LK. Conserva las exclusiones y no hace un barrido de RAM. Tampoco inicia DXE, microSD ni Linux.

Se toman 257 muestras desde la inicial hasta la de dos segundos, con una cadencia objetivo de 128 Hz. En cada una se leen los ocho registros de aislamiento y cinco de estado. Se publican el OR y el AND de los bits elegidos. Las lecturas son consecutivas y pueden perder pulsos entre muestras. El muestreo no escribe en esos registros. El arranque mantiene el manejo habitual del temporizador de vigilancia, la salida de pantalla y la solicitud de reinicio.

| Campo del panel | Interpretación |
| --- | --- |
| `CLK`, `APS`, `STATE` | Muestras con los bits 6, 7 y 11 de `R13` activos, respectivamente |
| `WAKE`, `BOX` | Actividad en los bits 16 a 19 de `Q2` y en el bit 24 de `Q3`. Solo se consulta el indicador del buzón |
| `DSP`, `SCP`, `CONN`, `MD` | Muestras con al menos un bit en los grupos 6 a 11 y 0 a 5 de `Q1`, y 14 a 19 y 0 a 13 de `Q0` |
| `CHG` junto a `BOX` | Transiciones en cualquiera de las cinco palabras enmascaradas, como máximo 256 |
| `ISO`, `AND`, `CHG` junto a `BAD` | Fallos de aislamiento en alguna muestra, fallos en todas y registros de aislamiento que cambiaron frente a la primera muestra |
| `BAD`, `LATE` | Muestras con alguna de las cinco palabras crudas a unos o las cinco a cero, y muestras terminadas al alcanzar o pasar el siguiente plazo |

El [mapa de SPM](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/drivers/misc/mediatek/base/power/spm/mt6779/mtk_spm_reg.h#L89-L94) sitúa `R13` y `Q0` a `Q3` en los desplazamientos `0x110` a `0x120` desde `0x10006000`. Se contrastaron los [bits de R13](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/drivers/misc/mediatek/base/power/spm/mt6779/pcm_def.h#L147-L178), los [campos de solicitud](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/drivers/misc/mediatek/base/power/spm/mt6779/mtk_spm_reg.h#L1087-L1178), las [lecturas del controlador](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/drivers/misc/mediatek/base/power/spm/mt6779/mtk_spm_internal.c#L140-L151) y la [agrupación por consumidor](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/drivers/misc/mediatek/base/power/spm/mt6779/mtk_spm_utils.c#L157-L179) con las fuentes de OPPO para MT6779. Esta referencia identifica indicadores de energía. Ninguno lleva una dirección de RAM.

**[Cuatro arranques de QEMU](../evidence/spm-machine-2026-12-26.json)** usaron el FD nativo de la prueba. El [modelo](../scripts/qemu-hardware/native-ram/oppo-spm.inc) exige el orden y ancho de cada acceso y las tres operaciones previas del temporizador de vigilancia. El lector decodifica el panel del framebuffer y espera el reinicio del invitado.

| Caso | Entrada | Lecturas de estado | Resultado |
| --- | --- | ---: | --- |
| Estable | EL1 | 3 341 | `CLK` y `STATE` en las 257 muestras, cero transiciones |
| Pulsos | EL2 | 3 341 | Dos muestras con `APS`, 128 con `WAKE`, 256 transiciones y un cambio de aislamiento `0x10` |
| Lectura a unos | EL1 | 3 341 | Una muestra inválida en `Q1` y dos transiciones |
| Árbol incompatible | EL2 | 0 | Se rechazó el enlace antes de la primera muestra |

Las cuatro máquinas reiniciaron. En una primera ejecución, leer el framebuffer durante el muestreo coincidió con 133 muestras tardías por caso válido. Con la primera lectura de pantalla a partir de los cinco segundos, los tres casos válidos dieron `LATE 0`. También se comprobaron 160 posiciones de bit en el host con ASan y UBSan y en ARM64 emulado. El análisis estático de esa compilación estimó 12 368 bytes de pila de SEC sobre 16 384.

**CPH2205, ColorOS F.72, 26 de diciembre.** El OPPO ejecutó el mismo FD que la simulación. En la [transcripción](../evidence/lk-spm-cph2205-2026-12-26.txt), el aviso de LK se superpone a las etiquetas de las dos últimas filas. Se restituyeron las etiquetas y los espacios según el formato de SEC. Las cifras se distinguen en la foto. El [resultado decodificado](../evidence/lk-spm-cph2205-2026-12-26.json) conserva las 257 muestras en los contadores, sin retrasos ni lecturas inválidas según los controles del panel.

| Lectura física | Resultado en las 257 muestras |
| --- | --- |
| `R13` enmascarado | `0x80000800` en OR y AND. Permanecieron activos los bits 31 (`DDR_EN_STATE`) y 11 (`SSPM_STATE`) |
| `Q0` a `Q3` enmascarados | OR y AND a cero. Tampoco se observaron solicitudes de reloj ni de fuente del procesador de aplicaciones en los bits 6 y 7 de `R13` |
| Aislamiento | `ISO 70 AND 70 CHG 00`. Fallaron EN, ACK y EN2 en cada muestra. Ninguna de las ocho palabras cambió durante esta lectura |
| Memoria | LK enumeró 509 568 KiB en el bloque estudiado. SEC añadió y probó 0 KiB de ese bloque |

Se repite la máscara de fallo del [24 de diciembre](#aislamiento-medido-en-el-cph2205). El nuevo panel resume las comprobaciones y no permite comparar cada bit crudo entre los dos arranques. El estado de SSPM no indica dónde lee o escribe. La ausencia de solicitudes observadas tampoco descarta DMA. Se conservan las exclusiones del bloque bajo y de los 182 400 KiB de prefijos. Sigue vigente el [resultado de MATCH](#match-en-el-cph2205) de 4 024 256 KiB. Esta vez no se arrancó Linux.

**Regreso a Android.** Había un 93 % de batería antes de la prueba y un 94 % al restaurar. Fastboot confirmó la escritura de la imagen original de recovery F.72 verificada localmente por SHA-256. ADB confirmó el arranque completo de ColorOS. No se releyó la partición ni se usó la microSD. [Reproducción en PC](BUILD.md#indicadores-de-spm-en-sec)

### GRAIN en el CPH2205

**26 de diciembre de 2026 · Placa física.** El Linux de diagnóstico arrancado por EDK2 superó por primera vez los **4 GiB de `MemTotal`** en este OPPO. La [transcripción](../evidence/linux-grain-cph2205-2026-12-26.txt) y los [contadores comprobados](../evidence/linux-grain-cph2205-2026-12-26.json) proceden de un arranque. Las doce líneas coinciden con los dos controles de [GRAIN en QEMU](#grain-en-qemu-sobre-el-mapa-conservador) con 512 identificadores y entrada EFI de índice 16, incluidas las firmas `C65AB528` y `55B26C3D`.

| Medida en KiB | [MATCH](#match-en-el-cph2205) | GRAIN | Cambio |
| --- | ---: | ---: | ---: |
| Disponible para uso general en EFI | 4 220 824 | 4 220 584 | −240 |
| Diferencia entre EFI general y `MemTotal` | 196 568 | 20 648 | −175 920 |
| Gestionada bajo la dirección de 4 GiB | 1 421 288 | 1 486 464 | +65 176 |
| Gestionada desde esa dirección | 2 602 968 | 2 713 472 | +110 504 |
| `MemTotal` | 4 024 256 | **4 199 936** | **+175 680** |

La ganancia neta de **171,5625 MiB** se obtuvo reduciendo el coste de Linux. Los 240 KiB de las dos entradas de LK dejaron de contar como EFI general. El kernel de diagnóstico mantiene una CPU en línea, usa páginas de 64 KiB, reduce el tamaño de la imagen y de las tablas de VFS, prescinde de controladores de almacenamiento y red y registra 8 MiB de SWIOTLB frente a los 64 MiB de MATCH. También cambia la configuración de CMA. Los 64 MiB de CMA de MATCH ya contaban como memoria gestionada. Estos dos arranques miden el efecto combinado.

En la misma foto se ve `RAM GRAIN PASS` con 616 488 KiB bajos, 114 412 KiB altos y 0 KiB ocupados. El barrido de patrones de DXE cubrió 730 900 KiB. Después, Linux revisó los metadatos de 98 304 PFN y no encontró ninguna página gestionada fuera del mapa permitido. `MemFree` fue **4 186 240 KiB**. Queda pendiente medir una asignación privada de 4 GiB sobre la placa. Se mantienen las reservas de SSMR, SSPM y conectividad y las exclusiones del perfil SLOT. Faltan 1 546 160 KiB para la referencia de ColorOS.

Fastboot confirmó la escritura del recovery F.72 desde el respaldo verificado. ADB confirmó el arranque completo de Android. Se retiraron los dos archivos temporales y se volvió a comprobar el resumen de `EFI/BOOT/BOOTAA64.EFI` de la tarjeta. La partición de recovery no se volvió a leer.

### GRAIN en QEMU sobre el mapa conservador

**26 de diciembre de 2026.** Con páginas de 64 KiB y un kernel reducido, los cinco arranques de Linux dieron **4 199 936 KiB de `MemTotal`**. Eso deja 5 632 KiB por encima de 4 GiB. `MemFree` al tomar la muestra fue de **4 186 240 KiB**, 8 064 KiB por debajo. Aquí se cuentan páginas. La [prueba de asignar 4 GiB a un proceso](#cuatro-gib-en-un-proceso-de-linux) usó otro mapa, exclusivo de QEMU.

[Registro de las seis ejecuciones](../evidence/ram-grain-2026-12-26.json) · [Cómo repetirlas](BUILD.md#linux-con-páginas-de-64-kib-sobre-slot) · [Recuento independiente](../scripts/ram_grain_checks.py)

| Controlador virtual y entrada EFI en FAT16 | Arranques de Linux | Descriptores | Firma EFI | Firma PFN |
| --- | ---: | ---: | --- | --- |
| 288 identificadores, índice 1 | 2 | 100 | `D710A29E` | `5F8C97A1` |
| 512 identificadores, índice 1 | 1 | 96 | `54E4E52C` | `55B26C3D` |
| 512 identificadores, índice 16 | 2 | 96 | `C65AB528` | `55B26C3D` |

Se cambió la cantidad de identificadores del GIC y la ubicación de la carpeta EFI en la raíz. La configuración de 512 con la entrada tardía había reproducido el mapa físico de [MATCH](#match-en-el-cph2205). La nueva comparación muestra que el total por sí solo no identifica la distribución física. Las firmas FNV-1a de 32 bits resumen los campos impresos de los descriptores ordenados por dirección y la clase de cada PFN. Una coincidencia de estas firmas admite colisiones. En la simulación se contrastaron también las regiones, atributos y tablas de ACPI mediante lecturas independientes por QMP.

**Alineación.** En una primera simulación con otro kernel de 64 KiB aparecieron 80 KiB adicionales al redondear los extremos de dos entradas de LK. Se descartó ese resultado. En GRAIN, SEC conserva el acceso original para el firmware y publica como reservados el ramdisk de 4 KiB y el árbol de 236 KiB. Ambos quedan fuera de la RAM de uso general. El diagnóstico comprueba sus bases, longitudes y tipos antes de construir los HOB. Los intervalos `[0x51c01000, 0x51c10000)` y `[0x5733b000, 0x57340000)` continúan ausentes. No se amplía ninguna reserva. El código de BDS consulta `TGran64` en la CPU de arranque antes de entrar en este perfil.

| Del mapa a las páginas de Linux | KiB |
| --- | ---: |
| Regiones de SLOT, sin los dos buffers de LK | 4 222 708 |
| Menos código y datos runtime, menos ACPI | 2 112 + 12 |
| EFI general | 4 220 584 |
| Páginas completas de 64 KiB contenidas en EFI general | 4 220 352 |
| Linux bajo la dirección de 4 GiB | 1 486 464 |
| Linux desde la dirección de 4 GiB | 2 713 472 |
| `MemTotal` de Linux | 4 199 936 |

El [proceso inicial](../scripts/qemu-hardware/linux-grain.c) agrupa las páginas EFI de 4 KiB en conjuntos de dieciséis. Rechaza cualquier PFN gestionado que contenga una sola página ajena a EFI general. Para los 6 GiB, `kpageflags` dio 65 624 PFN gestionados, 24 488 reservados y 8 192 ausentes. Este recuento distingue la representación de los huecos de la memoria presente de las zonas. Se cotejó con `zoneinfo`, `meminfo` y el mensaje de arranque. En KiB, `4 360 128 − 161 664 + 384 + 1 088 = 4 199 936`. Los dos últimos términos corresponden a la liberación del initrd y de las secciones de inicialización.

El observador TCG registró accesos de lectura y escritura de la CPU en las 182 725 páginas de 4 KiB del barrido. Fuera del plan solo registró lecturas de 20 KiB del árbol y escrituras en 10 200 KiB de pantalla, medidas por cobertura de páginas. No hubo accesos de datos de CPU a los 80 KiB excluidos. Los accesos que atraviesan una página se contabilizan en ambos extremos. Se observaron 2 658 y 2 595 en las dos ejecuciones, todos clasificados. La traza no incluye lecturas de instrucciones ni DMA de hardware.

En el sexto arranque se inyectó un error CRC de lectura. El modelo procesó 19 comandos de la tarjeta, no leyó ningún sector de los dos archivos y reinició antes de entrar a Linux. La consola final conservó las dos líneas de aprobación de plataforma y la de lectura de alimentación. Se ajustó el comprobador para esa posición de desplazamiento. El modelo de QEMU devolvió cero a la lectura de `GICD_TYPER2` en los cinco arranques de Linux, con el aviso de acceso no implementado que comprueba el ejecutor.

### Cuatro GiB en un proceso de Linux

**26 de diciembre de 2026 · Solo QEMU.** Un `MemTotal` de 4 GiB incluye páginas que Linux ya utiliza. Para medir cuánto puede recibir un proceso, el [ensayo](../scripts/run_ram_four_gib.py) arranca el mismo kernel ARM64 y el mismo initrd sobre dos mapas. Linux mantiene una CPU en línea, 64 MiB de CMA, 64 MiB de SWIOTLB y cero intercambio. [Contadores y huellas](../evidence/ram-four-gib-2026-12-26.json) · [Reproducción](BUILD.md#cuatro-gib-en-un-proceso-de-linux)

| Medida en KiB | 18 franjas | 29 franjas |
| --- | ---: | ---: |
| Memoria añadida al perfil SLOT por el modelo | 184 248 | 296 844 |
| Memoria EFI de uso general | 4 405 068 | 4 517 664 |
| `MemTotal` de Linux | 4 197 896 | 4 308 224 |
| Diferencia respecto a 4 194 304 | +3 592 | +113 920 |
| `MemFree` antes de asignar, sin complementos | 4 163 572 | 4 272 380 |
| Asignación comprobada | 0 | 4 194 304 |

**Control de admisión.** En la copia virtual de PID 1 se pidió una asignación anónima privada de 4 GiB y se redujo de 256 a 64 MiB el margen libre exigido antes de empezar. El intervalo permitido de `MemTotal` pasó a 4 259 840–4 350 000 KiB. Con 18 franjas fallaron ambos criterios. Faltaban 30 732 KiB libres incluso para la asignación sola. El invitado devolvió `END 1` antes de `mmap`. El perfil habitual de 3,5 GiB conserva su margen y sus límites.

**Límite de la tabla.** El selector virtual `QVL` de versión 3 abarca las 29 franjas interiores de 10 MiB, separadas por pasos de 16 MiB. Desde `0x58600000` hasta el extremo exclusivo `0x75000000`, cada franja deja fuera una página de 4 KiB situada a 5 MiB del comienzo. Los 58 fragmentos más las 43 entradas iniciales ocupan los **101 puestos del plan de SEC**. El mapa EFI final consta de **157 descriptores**. Las dos cifras cuentan estructuras distintas. Los 11 pares extra aportaron 112 596 KiB a EFI y 110 328 KiB a Linux frente a las 18 franjas. Los 2 268 KiB restantes se retuvieron en el arranque. De los 4 308 224 KiB gestionados, 1 718 132 estaban bajo la dirección de 4 GiB y 2 590 092 a partir de ella.

**Del firmware al proceso.** SEC mantuvo 94 intervalos ocupados hasta el barrido. DXE verificó 913 332 KiB bajos y 114 412 KiB altos. En cada una de las dos ejecuciones instrumentadas, el primer observador comprobó los patrones y la relectura final de 131 551 232 palabras de 64 bits. Registró accesos a las 58 páginas vecinas de los huecos y ninguno de datos de CPU a las 29 páginas excluidas hasta el reinicio. De los 1 027 744 KiB del barrido, Linux retuvo 57 896 y gestionó 969 848. El proceso recibió 931 356 y 927 260 KiB de esa parte en las dos ejecuciones. En ambas utilizó todos los fragmentos nuevos.

El proceso escribió una función de cada dirección virtual, leyó el valor y repitió la operación con el complemento. El segundo observador verificó **1 073 741 824 escrituras y otras tantas lecturas** por ejecución, de ocho bytes cada una. Los dos patrones conservaron el orden virtual a físico en las 1 048 576 páginas distintas. Se contrastaron cuatro lecturas de `pagemap`, cinco de `kpageflags` y las comprobaciones de residencia de `mincore`. El tramo virtual estaba vacío antes de escribir y después de liberarlo.

| Asignación de 4 GiB | Bajo 4 GiB en KiB | Desde 4 GiB en KiB | `MemFree` tras verificar en KiB | `MemAvailable` en KiB |
| --- | ---: | ---: | ---: | ---: |
| Sin complementos, según Linux | 1 666 984 | 2 527 320 | 57 396 | 0 |
| Observadores, primera | 1 667 992 | 2 526 312 | 58 476 | 0 |
| Observadores, segunda | 1 667 992 | 2 526 312 | 57 612 | 0 |

A los diez segundos de liberar la asignación, la suma de las listas libres del asignador y las listas por CPU superó en 16 KiB el valor previo en las tres ejecuciones. Los contadores se leen de forma sucesiva. Los cuatro invitados de la tabla y del registro reiniciaron. El margen bajo presión impide tratar el resultado como una recomendación de uso sostenido.

**Repetibilidad.** En la preparación y las comprobaciones posteriores hubo tres intentos sin observadores en que el invitado salió sin entregar el informe de Linux. La fila sin complementos recoge el primero de tres arranques consecutivos que sí terminaron. En una serie de cinco arranques adicionales se reprodujo uno de esos tres fallos. En ese caso la salida de firmware llegó a `END`, sin panel de resultados de Linux. Otros diez ensayos con consola temprana PL011 activada terminaron con `END 0`. Cambiar la consola modifica el firmware y los tiempos. La causa de los fallos sigue abierta.

**Límite físico.** En el modelo posterior a las exclusiones, ninguna de las seis solicitudes cabe sobre los fragmentos. Reponer una página permite 80 inicios de SSPM y reponer las 29 permite 2 320. Antes de esas exclusiones podrían cruzar los fragmentos 6 960 ubicaciones de SSPM, 7 583 de ADSP y 21 de SSMR. Los observadores de CPU de QEMU no miden el DMA de la placa. El OPPO conserva el [mapa físico de MATCH](#match-en-el-cph2205) y [el resultado de BANK](#bank-en-el-cph2205).

### Dieciocho páginas excluidas en QEMU

**26 de diciembre de 2026.** [Cuatro arranques](../evidence/ram-low-guards-2026-12-26.json) comparan la posición intermedia de 18 franjas con tres variantes que separan cada franja en dos. Se usó una CPU virtual, el mismo kernel y el mismo initrd. Los cuatro invitados reiniciaron por sí mismos. [Reproducción](BUILD.md#franjas-con-una-página-excluida)

| Caso virtual | Intervalos retenidos desde SEC | Barrido verificado en KiB | `MemTotal` en KiB |
| --- | ---: | ---: | ---: |
| Franjas enteras | 5 | 730 900 | 4 197 972 |
| Separadas, retención original | 5 | 0 | Detención antes de Linux |
| Separadas, se retienen además los 36 fragmentos | 41 | 0 | Detención antes de Linux |
| Separadas, se retienen también las 31 franjas del barrido anterior | 72 | 915 148 | 4 197 896 |

**Los dos rechazos.** Los tres casos con separación usan el mismo árbol sintético. En las dos detenciones, la página `[0xaffff000, 0xb0000000)` ya pertenecía a servicios de arranque dentro de una de las 31 franjas antiguas. El control `high sweep coverage` detuvo el ensayo antes de escribir los patrones. El último caso retiene desde SEC cada intervalo que se va a probar, comprueba la cobertura y conserva la liberación previa a `StartImage`.

**Coste medido de 76 KiB.** A partir de `0x60600000` y cada 16 MiB, el primer fragmento ocupa 5 120 KiB, le siguen 4 KiB excluidos y luego 5 116 KiB. La última franja termina en `0x72000000`. Las 18 páginas suman 72 KiB. Quedaron fuera de la memoria presente y Linux las clasificó con `RESERVED`. El mapa EFI pasó de 125 a 138 entradas de 48 bytes. Los datos útiles ocupaban 6 000 y 6 624 bytes. La [cabecera del mapa](https://github.com/gregkh/linux/blob/v6.12.117/include/linux/efi.h#L501-L508) leída en la máquina virtual indicó capacidades de 7 680 y 8 304 bytes. El [cargador de Linux](https://github.com/gregkh/linux/blob/v6.12.117/drivers/firmware/efi/libstub/mem.c#L17-L54) deja espacio para más descriptores. Con los 64 bytes anteriores a la primera entrada, la ocupación pasa de dos páginas a tres. Al cotejar los números físicos de página, 88 KiB dejaron de estar gestionados y 12 KiB pasaron a estarlo. Se movió la raíz ACPI de 4 KiB sin cambiar su tamaño.

**Comprobación independiente.** En un [quinto arranque con el observador TCG](../evidence/ram-guard-watch-2026-12-26.json), las 228 787 páginas retenidas completaron dos escrituras, dos verificaciones y una lectura final de 117 138 944 palabras de 64 bits por pasada. Las 36 páginas vecinas registraron 2 560 accesos cada una durante el barrido. No se registraron lecturas ni escrituras de datos de CPU en las 18 separaciones durante el barrido ni después del último control de EFI hasta el reinicio. El observador comprobó escrituras en los 16 bytes iniciales del informe de Linux. Esta observación excluye las transferencias DMA, las operaciones de caché y lo que hiciera LK antes del arranque virtual.

**Qué se sabe del teléfono.** En el [recovery F.72 archivado](../evidence/low-recovery-2026-12-26.json) el kernel gestionaba los 509 568 KiB de ese bloque de LK. Ninguna de las 287 operaciones de `memblock` registradas lo intersectó. Al colocar las seis solicitudes desde la dirección más alta posible, cada uno de los 720 órdenes dio el mismo resultado con el bloque entero, con las franjas enteras, con los 36 fragmentos y sin el bloque. Hubo dos distribuciones, de las que 360 órdenes reprodujeron la observada. Solo cambiaron CONN y Wi-Fi entre distribuciones.

**Límite de la prueba.** Ninguna de las seis solicitudes nuevas alcanza los fragmentos si respeta todas las exclusiones del modelo. Devolver una sola página permite 80 inicios de SSPM y devolver las 18 permite 1 440. Antes de aplicar esas exclusiones hay 4 320 inicios posibles de SSPM, 4 767 de ADSP y 21 de SSMR que podrían tocar los fragmentos. Que el recovery los gestionara más tarde deja abierto su uso anterior. Se añadieron **0 KiB** al OPPO.

### Coste de SWIOTLB en Linux directo

**25 de diciembre de 2026.** En [30 arranques de QEMU sin disco](../evidence/ram-swiotlb-2026-12-25.json), pasar de 64 a 16 MiB de SWIOTLB aumentó `MemTotal` en **49 728 KiB** en cada modelo. Se mantuvieron el kernel, el archivo de inicio y los intervalos de cada modelo. Los valores son KiB medidos por Linux directo, con una CPU en línea y ocho posibles.

| Capacidad efectiva | SLOT | SLOT con parte de dos búferes de LK | Ampliación sin los 30 prefijos, con dos áreas CMA |
| --- | ---: | ---: | ---: |
| 64 MiB | 4 024 184 | 4 140 356 | 5 705 600 |
| 32 MiB | 4 057 336 | 4 173 508 | 5 738 752 |
| 16 MiB | 4 073 912 | 4 190 084 | 5 755 328 |
| 8 MiB | 4 082 200 | 4 198 372 | 5 763 616 |
| 4 MiB | 4 086 344 | 4 202 516 | 5 767 760 |
| 2 MiB | 4 088 416 | 4 204 588 | 5 769 832 |

**Distribución.** Los 48 MiB de diferencia aportaron 49 152 KiB por debajo de 4 GiB. La ganancia adicional de 576 KiB en la zona alta coincide con el coste de 24 576 entradas de 24 bytes en ARM64. La [unidad del parámetro](https://github.com/gregkh/linux/blob/v6.12.117/Documentation/admin-guide/kernel-parameters.txt#L6103-L6111) es un [bloque de 2 KiB](https://github.com/gregkh/linux/blob/v6.12.117/include/linux/swiotlb.h#L24-L33). El kernel [redondea el número de bloques](https://github.com/gregkh/linux/blob/v6.12.117/kernel/dma/swiotlb.c#L112-L152) y reserva por separado los [metadatos](https://github.com/gregkh/linux/blob/v6.12.117/kernel/dma/swiotlb.c#L368-L383) de [cada bloque](https://github.com/gregkh/linux/blob/v6.12.117/kernel/dma/swiotlb.c#L62-L75). Con ocho áreas, las solicitudes equivalentes a 1, 9 y 17 MiB produjeron 2, 16 y 32 MiB. Se verificó el intervalo asignado en el registro y su pertenencia a las páginas retenidas. El control sin parámetro coincidió con el de 64 MiB explícitos.

**Qué queda condicionado.** La columna intermedia añade los [122 552 KiB de dos búferes de LK fuera del alcance calculado de Wi-Fi y CONN](#dos-búferes-devueltos-por-lk). A 8 MiB supera los 4 GiB por solo 4 068 KiB. SSPM y ADSP aún podrían ocupar esas páginas. La última columna supone disponibles las demás zonas bajas y los 400 MiB de SSMR como CMA reutilizable. A 16 MiB supera la referencia de ColorOS en 9 232 KiB. Ninguna de las dos ampliaciones está autorizada en el OPPO.

**Alcance.** SWIOTLB permite [transferencias DMA que necesitan un búfer intermedio](https://docs.kernel.org/6.12/core-api/swiotlb.html). Reducirlo puede dejar peticiones simultáneas sin espacio. Los 30 arranques miden capacidad de RAM sin tráfico de dispositivos. El firmware y el perfil físico mantienen el valor original. [Reproducción](BUILD.md#coste-de-swiotlb-en-linux-directo)

### Saturación y fragmentación de SWIOTLB en QEMU

**25 de diciembre de 2026.** Linux aceptó 512 asignaciones simultáneas de 128 KiB con 64 MiB de SWIOTLB y 128 con 16 MiB. En ambos tamaños falló una solicitud de 256 KiB cuando la mitad de la reserva seguía disponible en huecos de 128 KiB. Al liberar el bloque vecino del primer hueco, Linux aceptó los 256 KiB precisamente allí. El resultado se repitió en los seis tamaños efectivos del [ensayo de 27 arranques](../evidence/ram-dma-2026-12-25.json). [Cómo repetirlo](BUILD.md#saturación-y-fragmentación-de-swiotlb-en-qemu)

| Reserva efectiva (MiB) | Solicitudes simultáneas de 128 KiB | KiB libres al fallar la de 256 KiB | Mapeos correctos (igual número de liberaciones) | `MemTotal` del invitado (KiB) |
| ---: | ---: | ---: | ---: | ---: |
| 64 | 512 | 32 768 | 1 026 | 4 024 180 |
| 32 | 256 | 16 384 | 514 | 4 057 332 |
| 16 | 128 | 8 192 | 258 | 4 073 908 |
| 8 | 64 | 4 096 | 130 | 4 082 196 |
| 4 | 32 | 2 048 | 66 | 4 086 340 |
| 2 | 16 | 1 024 | 34 | 4 088 412 |

**Método.** El [módulo del invitado](../scripts/qemu-hardware/swiotlb-consumer/lab_dma.c) asignó páginas propias por encima de 4 GiB. Comprobó un mapeo directo con una máscara de 64 bits y pasó a una de 32 bits para activar la [ruta de SWIOTLB](https://github.com/gregkh/linux/blob/v6.12.117/kernel/dma/direct.h#L76-L99). Cada ronda llenó la reserva con identificadores DMA distintos. El primer llenado incluyó el ensayo de fragmentación. En el segundo se liberaron los bloques en orden inverso. Al liberar cada bloque se verificaron su índice y todos sus bytes de relleno. Los tres rechazos esperados fueron uno en cada llenado completo y otro por [falta de espacio contiguo](https://github.com/gregkh/linux/blob/v6.12.117/kernel/dma/swiotlb.c#L1323-L1332).

**Controles.** Para cada cantidad solicitada se arrancó con el árbol original de la prueba de presupuesto, con una propiedad inerte y con otra del mismo tamaño que activaba el ensayo. Las dos primeras variantes rechazaron el módulo con `ENODEV`. En la tercera, el [máximo registrado por Linux](https://github.com/gregkh/linux/blob/v6.12.117/kernel/dma/swiotlb.c#L1618-L1623) alcanzó el total de ranuras y el uso final volvió a cero. Añadir cualquiera de las dos propiedades coincidió con 4 KiB menos de memoria alta gestionada **antes** de cargar el módulo. Los 4 KiB se observaron en Linux directo, sin relación demostrada con `PRE` de DXE.

La simulación mide lo que admite la API de Linux con estos tamaños y esta alineación. Ningún periférico transfirió datos. Falta conocer las solicitudes simultáneas de los controladores reales y sus necesidades de alineación. El OPPO conserva los 64 MiB.

### Migración de memoria bajo carga en QEMU

**24 de diciembre de 2026, dos series de cinco arranques virtuales.** Se probó si el Linux de laboratorio puede usar una región alta para un proceso y entregarla después a un controlador. Se usó el modelo SLOT con una zona CMA baja de 64 MiB y una zona CMA alta de 400 MiB a partir de `0x1a6000000`. El total de Linux se mantuvo en 4 428 888 KiB. Cada fila muestra un arranque de la [serie publicada](../evidence/ram-cma-migration-2026-12-24.json). [Reproducción](BUILD.md#migración-de-memoria-bajo-carga-en-qemu)

| Primera petición del controlador | Páginas altas del proceso al inicio de la petición | Migradas en la primera petición | Migradas en la segunda petición de 400 MiB |
|---|---:|---:|---:|
| 400 MiB | 96 635 | 96 635 | 0 |
| 256 y 80 MiB | 97 612 | 81 228 | 16 384 |
| 80 y 256 MiB | 97 578 | 81 194 | 16 384 |
| Cancelación tras 256 MiB | 97 606 | 60 742 | 36 864 |
| Sin enlace `memory-region` | 97 581 | 0 | 0 |

El proceso conservó 917 504 páginas de 4 KiB. En los cuatro casos con enlace, cada página que tuvo que abandonar la región alta terminó por debajo de 4 GiB. La cancelación devolvió el tramo al asignador y las páginas migradas permanecieron en su nueva ubicación. En el último caso ambas solicitudes fueron rechazadas. Ninguna página del proceso se superpuso con un tramo en uso por el controlador. En cada arranque TCG verificó 3 758 096 384 accesos a palabras de 64 bits del proceso. Los siete recuentos de páginas por arranque permitieron comparar los mapas antes, durante y después de la carga.

Al finalizar, las 102 400 páginas de la zona alta estaban libres. En el caso sin enlace, 100 353 estaban en el asignador general y 2 047 en la lista local de la CPU. Estas últimas explican los 8 188 KiB que faltaban en `CmaFree` respecto a los 472 064 KiB del inicio. En la región baja permanecieron 768 páginas con referencias en todos los recuentos. La diferencia final entre las listas libres de todo el sistema y las del inicio fue de 12 KiB en cada caso. Véanse la [contabilidad del asignador](https://github.com/torvalds/linux/blob/v6.12/mm/page_alloc.c#L596-L604), el [retorno desde la lista local](https://github.com/torvalds/linux/blob/v6.12/mm/page_alloc.c#L1125-L1145) y la [estructura por CPU](https://github.com/torvalds/linux/blob/v6.12/include/linux/mmzone.h#L642-L656).

El consumidor utilizó la API de DMA de Linux y comprobó las marcas con la CPU. No hubo transferencias por un dispositivo físico. El ensayo no ejecuta EDK2, el firmware del módem ni el servicio seguro del OPPO. SSMR sigue excluido del mapa físico.

### Zonas de ColorOS en el CPH2205

**24 de diciembre de 2026, teléfono en ColorOS F.72.** Se obtuvieron tres lecturas filtradas de `/proc/zoneinfo` y `/proc/meminfo` durante una misma sesión de Android, sin reiniciar. Los recuentos de páginas presentes y gestionadas coincidieron entre las tres lecturas. La última confirmó el modo normal y las páginas de 4 KiB. La referencia del proyecto sigue siendo **5 746 096 KiB**. Esta vez se midieron **5 746 100 KiB**, una página más. [Contadores y cálculos](../evidence/coloros-zones-cph2205-2026-12-24.json) y [reproducción](BUILD.md#zonas-de-coloros-y-comparación-con-recovery-y-slot).

| Zona o total, KiB | Instalados | Fuera de la zona | Huecos internos | Presentes | Presentes sin gestionar | Gestionados |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| DMA32, por debajo de la dirección de 4 GiB | 3 145 728 | 0 | 266 692 | 2 879 036 | 164 224 | 2 714 812 |
| Normal, desde esa dirección | 3 145 728 | 4 | 0 | 3 145 724 | 114 436 | 3 031 288 |
| **Total** | **6 291 456** | **4** | **266 692** | **6 024 760** | **278 660** | **5 746 100** |

La zona Movable estaba vacía. El límite de 4 GiB divide el espacio de direcciones en dos tramos de 3 GiB porque la DRAM comienza en `0x40000000`. Los bancos físicos de LK son de 2 y 4 GiB. El código publicado de OPPO explica [los tres contadores por zona](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/include/linux/mmzone.h#L393-L405), [cómo se imprimen](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/mm/vmstat.c#L1516-L1525) y [qué muestra `MemTotal`](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/fs/proc/meminfo.c#L62-L65). Aquí la suma observada de páginas gestionadas coincide exactamente con `MemTotal`. `CmaTotal` fue 409 600 KiB. El número de páginas libres de CMA puede variar entre consultas. Ningún contador agregado identifica sus direcciones ni prueba el aislamiento de un dispositivo.

| Arranques distintos, KiB | Presentes | Presentes sin gestionar | `MemTotal` |
| --- | ---: | ---: | ---: |
| [Kernel de recovery con inicio mínimo](../evidence/linux-recovery-ram-cph2205-2026-12-15.json) | 6 119 160 | 162 920 | 5 956 240 |
| ColorOS durante las tres lecturas | 6 024 760 | 278 660 | 5 746 100 |
| [Linux mediante SLOT](#espacio-de-la-imagen-medido-en-el-cph2205) | 4 360 368 | 336 116 | 4 024 252 |

* El recovery presenta **94 400 KiB más** que ColorOS, todos en el total por debajo de 4 GiB. El tramo alto de ambos cuenta 3 145 724 KiB. Hay además 115 740 KiB menos presentes sin gestionar en recovery. La diferencia neta es 210 140 KiB. La igualdad de cifras altas no demuestra que coincidan los propietarios entre arranques.
* Frente a SLOT, ColorOS presenta **1 664 392 KiB más** y retiene **57 456 KiB menos** dentro de lo presente. Otra comprobación parte del mapa EFI general de SLOT. Los totales gestionados por ColorOS lo superan en 1 227 988 KiB bajos y 297 288 KiB altos. Al sumar los 196 572 KiB entre EFI y Linux se obtiene en ambos cálculos la diferencia de **1 721 848 KiB**. La distancia a la referencia histórica sigue en 1 721 844 KiB.
* **Límite condicionado.** Conservar los 400 MiB altos de SSMR y la última página de DRAMC deja como máximo 2 736 124 KiB altos. Incluso sumando los 2 879 036 KiB bajos presentes en ColorOS y suponiendo coste cero del sistema, se alcanzarían 5 615 160 KiB. Faltarían 130 936 KiB para la referencia. Esta cuenta supone el mismo total bajo presente de Android. No localiza páginas recuperables ni cambia el mapa de SLOT.

### Páginas gestionadas por el recovery de fábrica

**25 de diciembre de 2026.** El [recuento por dirección](../evidence/recovery-pages-2026-12-25.json) reconstruye los **5 956 240 KiB** de un arranque de diagnóstico con el kernel F.72 de recovery. El [analizador](../scripts/inspect_recovery_pages.py) cruza 287 operaciones de `memblock`, el árbol de dispositivos, los recursos de `/proc/iomem` y los contadores del mismo arranque. Las lecturas de ColorOS y de PLACE proceden de otros arranques. [Cómo reproducir la cuenta](BUILD.md#recuento-del-recovery-por-dirección)

| Direcciones físicas | Presentes en recovery (KiB) | Retenidos (KiB) | Gestionados en recovery (KiB) | Gestionados en ColorOS (KiB) | Recovery menos ColorOS (KiB) |
| --- | ---: | ---: | ---: | ---: | ---: |
| Desde 1 hasta 4 GiB | 2 973 436 | 44 412 | 2 929 024 | 2 714 812 | +214 212 |
| Desde 4 hasta 7 GiB | 3 145 724 | 118 508 | 3 027 216 | 3 031 288 | −4 072 |
| Total | 6 119 160 | 162 920 | **5 956 240** | **5 746 100** | **+210 140** |

**Qué faltaba en la traza.** Al aplicar cada liberación en bytes y redondear una sola vez la unión de reservas, quedan dos diferencias con los recursos del kernel.

* El FDT ocupa 241 386 bytes desde `0x57300000`, equivalentes a 236 KiB en páginas. En la referencia de OPPO, [la reserva del árbol](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/arch/arm64/kernel/setup.c#L183-L203) ocurre [antes de procesar los parámetros tempranos](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/arch/arm64/kernel/setup.c#L293-L303), incluido [el que habilita los mensajes de `memblock`](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/mm/memblock.c#L1729-L1739). El recurso reservado coincide con esas 59 páginas.
* `Kernel data` sigue cubriendo dos páginas que `paging_init` liberó en el evento 263. La comparación excluye esos 8 KiB del saldo retenido.

Se incluyen los 409 600 KiB de [CMA activada por Linux](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/mm/cma.c#L107-L136) entre las páginas gestionadas. Al saldo reservado al arrancar, 164 844 KiB, se le descuentan los [1 600 KiB de inicialización](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/arch/arm64/mm/init.c#L596-L601) y los [324 KiB completos del ramdisk](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/arch/arm64/mm/init.c#L612-L617). Su última página parcial queda fuera de la [liberación de páginas completas](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/mm/page_alloc.c#L6927-L6934). La suma concuerda con `MemTotal`. Las ubicaciones se reconstruyeron a partir de reservas y liberaciones. No hubo lectura directa del estado de cada página en ese recovery.

**Qué explica la diferencia.** Abajo hay 94 400 KiB más presentes y 119 812 KiB menos retenidos en recovery. Arriba hay la misma cantidad presente y 4 072 KiB más retenidos. La petición `setup_log_buf` de 4 MiB del diagnóstico toca 4 100 KiB altos. Comparte sus dos páginas extremas con otras reservas, lo que deja 4 092 KiB exclusivos en esa distribución. Quedan 20 KiB entre esa cifra y la diferencia alta. Para establecer una relación causal falta la distribución de reservas del arranque normal.

**Comparación con PLACE.** Al superponer los [intervalos del modelo de SLOT](../scripts/ram_budget_shapes.py), 4 060 708 KiB gestionados por recovery caen dentro y 1 895 532 KiB fuera. Dentro quedan 21 804 KiB más en la zona baja y 14 652 KiB más en la alta que los totales de [PLACE en el OPPO](#place-en-el-cph2205). El saldo completo es `1 895 532 + 36 456 = 5 956 240 − 4 024 252` KiB. Los dos kernels tienen costes y dispositivos distintos. La superposición no localiza los huecos de ColorOS ni demuestra que EDK2 pueda reutilizar las páginas externas sin coordinación.

### Páginas libres de CMA y límites por zona

**24 de diciembre de 2026, ColorOS F.72 en el CPH2205.** En tres lecturas nuevas, la distribución estable de las zonas coincidió con la de la tabla anterior. Se leyeron los dos contadores de `nr_free_cma` entre dos consultas de `CmaFree`. Cada página vale 4 KiB. Las [tres mediciones](../evidence/coloros-cma-cph2205-2026-12-24.json) pertenecen a una sesión de Android. No hubo reinicios ni lecturas del contenido de esas páginas.

| Medición en KiB | Global antes | DMA32 | Normal | Global después |
| --- | ---: | ---: | ---: | ---: |
| 1 | 9 600 | 0 | 9 208 | 9 208 |
| 2 | 9 108 | 0 | 9 108 | 9 288 |
| 3 | 9 476 | 0 | 9 476 | 9 520 |

Las páginas libres de CMA observadas estaban en la zona alta. El contador global cambió entre consultas las tres veces. Un cero en la zona baja sólo indica que en esa lectura no había páginas libres contabilizadas allí. El [kernel publicado de OPPO](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/fs/proc/meminfo.c#L144-L146) toma `CmaTotal` de [las áreas declaradas](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/mm/cma.c#L202-L216) y `CmaFree` del estado global. Para [activar un área](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/mm/cma.c#L96-L132) comprueba que pertenezca a una sola zona. Al [iniciar sus bloques](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/mm/page_alloc.c#L1763-L1789) ajusta la cuenta gestionada. Sin el número de áreas activas y sus límites, los 409 600 KiB declarados y las muestras libres no identifican los 400 MiB de SSMR.

**Qué puede deducirse de los recuentos.** Si se representan las páginas gestionadas de cada zona como un subconjunto de sus páginas presentes, para una región de tamaño `R` dentro de una zona de extensión `U` como máximo `U − R` páginas pueden quedar fuera de la región. Con `M` páginas gestionadas en la zona, al menos `máx(0, M + R − U)` caen dentro. Para las presentes se usa la misma fórmula con su contador. El [verificador](../scripts/inspect_coloros_cma.py) cruza estos límites con intervalos de direcciones de otros arranques.

| Conjunto de direcciones, KiB | Tamaño | Mínimo presente | Mínimo gestionado |
| --- | ---: | ---: | ---: |
| Zona baja fuera del plan SLOT | 1 659 144 | 1 392 452 | 1 228 228 |
| Ocho intervalos de LK | 564 800 | 298 108 | 133 884 |
| Mayor de esos ocho | 509 568 | 242 876 | 78 652 |
| Banda de SSPM | 524 288 | 257 596 | 93 372 |
| Unión de los ocho y la banda | 1 089 088 | 822 396 | 658 172 |
| Direcciones históricas de SSMR | 409 600 | 409 600 | 295 164 |

La última fila se obtiene también al restar los 114 436 KiB presentes sin gestionar de toda la zona alta a los 409 600 KiB de `[0x1a6000000, 0x1bf000000)`. Las filas se solapan y cada mínimo corresponde al conjunto completo de esa fila. El cálculo no identifica páginas individuales, su función actual ni su estado DMA en recovery. **No se agrega RAM al mapa del teléfono.** [Reproducción](BUILD.md#verificación-de-las-muestras-de-cma)

### Dos búferes devueltos por LK

Los [dos arranques de recovery con el kernel original](../evidence/lk-buffers-2026-12-24.json) identifican el espacio de trabajo de 128 MiB y el del ramdisk de 64 MiB. Solo la primera captura se asocia con el registro de LK. En dos secuencias completas que podrían estar repetidas, LK asignó los dos búferes antes de descomprimir el kernel y los devolvió antes de la comprobación final. El destino de la imagen de Linux y el del ramdisk coinciden con el registro de entrega.

Los archivos iniciales de 332 556 y 333 533 bytes de las dos capturas ocupan los mismos **328 KiB** una vez redondeados a páginas. En la segunda captura, `memblock` reservó esas páginas antes de las seis solicitudes dinámicas. La liberación de las páginas completas del ramdisk llegó después, en el evento 1 383, y aportó 324 KiB. Por tanto, devolver un búfer en LK no acredita que todas sus páginas estén libres al entrar en el kernel.

| Tramo de LK con fin exclusivo | Tamaño (KiB) | Tras excluir las páginas del ramdisk (KiB) |
| --- | ---: | ---: |
| `48c00000–50c00000` | 131 072 | 131 072 |
| `51c00000–55c00000` | 65 536 | 65 208 |
| Total | 196 608 | 196 280 |

El análisis da dos respuestas a preguntas diferentes.

* **Qué pasa con la política descendente del kernel original.** Los 720 órdenes de las seis solicitudes se ensayaron dejando disponibles los dos tramos salvo los 328 KiB. Los 720 evitaron los dos búferes. Hubo dos distribuciones y 360 órdenes coincidieron con las seis ubicaciones de la traza.
* **Qué permite la geometría si se desconoce la política.** Al enumerar los inicios válidos con las exclusiones fijas `no-map`, tanto SSPM como ADSP pueden alcanzar por separado los 196 280 KiB. Es el conjunto de ubicaciones posibles de cada petición, no el tamaño de la petición ni una observación de acceso. La unión de los intervalos posibles de Wi-Fi y CONN cubre 73 728 KiB. Quedarían como máximo 122 552 KiB fuera de esa unión, todavía sujetos a los demás propietarios.

Entre SLOT y 4 GiB útiles hay **170 052 KiB**. Incluso si las páginas fuera de la unión de radio fueran utilizables sin coste adicional, faltarían 47 500 KiB para ese hito. Los búferes siguen excluidos. Ninguna de estas reconstrucciones demuestra la ausencia de DMA en otra entrega. [Reproducción en PC](BUILD.md#duración-de-los-búferes-y-orden-de-los-avisos-de-emi)

### Solicitudes que alcanzan los ocho intervalos bajos

El [análisis de las ocho regiones](../evidence/low-owners-2026-12-24.json) usa la captura privada de recovery y coteja las longitudes con la [lectura de SEC](#aislamiento-medido-en-el-cph2205). Los 508 KiB ya verificados en `0x7fa41000` quedan fuera de este cálculo. Ninguna de las seis ubicaciones observadas en el recovery de diciembre se solapaba con los 564 800 KiB pendientes. Para evaluar otras ubicaciones, el análisis solo considera barreras las reservas fijas `no-map`. Un búfer temporal de LK se puede devolver antes de la asignación.

| Solicitud | Tamaño en KiB | Inicios alineados que tocan algún intervalo | Unión alcanzable en KiB |
| --- | ---: | ---: | ---: |
| SSPM | 5 184 | 8 929 | 564 800 |
| ADSP | 16 384 | 8 984 | 558 144 |
| CMA de SSMR | 409 600 | 21 | 544 256 |
| Wi-Fi | 6 144 | 35 | 204 800 |
| Conectividad | 4 096 | 35 | 139 264 |
| SCP | 3 584 | 35 | 121 856 |

Las filas se solapan. Cada una considera por separado todos los inicios posibles, incluso los que empiezan antes de las ocho regiones. La columna final mide la unión de esas posibilidades. La solicitud de SSPM ocupa solo 5 184 KiB por asignación. La enumeración y el cálculo directo de los extremos alineados coinciden página por página.

En **4 608 KiB** la única solicitud que podría cruzar las páginas es SSPM. Son `[0x47d80000, 0x47dd0000)`, `[0x47fd0000, 0x48000000)` y `[0x48600000, 0x48a00000)`. La última región corresponde a los 4 MiB superiores del intervalo de 6 MiB. Wi-Fi también podría tocar los 2 MiB inferiores. Aunque se pruebe la ubicación de SSPM, queda por descartar DMA autónomo y respetar las demás exclusiones. Los perfiles EDGE y SLOT excluyen los ocho intervalos.

### Alcance de los bloques de SSPM

El [cálculo en la PC](../evidence/sspm-blocks-2026-12-25.json) coloca una solicitud de 5 184 KiB, alineada a 64 KiB, dentro de `[0x40000000, 0xa0000000)`. Descarta cualquier inicio que invada una reserva fija `no-map`. Aplica los [ocho tamaños del MT6779](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/drivers/misc/mediatek/sspm/sspm_reservedmem_define_mt6779.h#L12-L52) en [orden contiguo](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/drivers/misc/mediatek/sspm/sspm_reservedmem.c#L124-L135), corta las intersecciones en bytes y luego cuenta las páginas tocadas. La ubicación registrada en el recovery, `[0x9faf0000, 0xa0000000)`, dejó los tres tramos intactos.

| Inicio del tramo | KiB | Bases posibles | Bloques que podrían tocarlo |
| --- | ---: | ---: | --- |
| `0x47d80000` | 320 | 5 | Servicio de SSPM |
| `0x47fd0000` | 192 | 40 | Servicio, PWRAP, PMIC, UPD, QOS, SWPM y MET |
| `0x48600000` | 4 096 | 64 | MET, SMI y relleno |

Las cinco bases de la primera fila también aparecen en la segunda. De **104 bases distintas**, 88 se cruzan con el búfer temporal `lk_addr_mb`. Las 40 que tocan alguno de los dos primeros tramos invadirían al menos 2 624 KiB de ese búfer. Si LK todavía lo ocupara, quedarían 16 ubicaciones entre `0x48400000` y `0x484f0000`, todas en contacto con el último tramo. LK devuelve el búfer, así que esta condición solo acota el caso en que siga ocupado.

En ese último tramo, las uniones por separado dan 4 052 KiB de MET, 2 304 KiB de SMI y 512 KiB de relleno. Se solapan entre ubicaciones alternativas. En una sola asignación, SMI alcanza como máximo 36 KiB y los ocho bloques juntos llegan a 4 088 KiB de los tres tramos. Solo el relleno puede alcanzar las dos páginas finales `[0x489fe000, 0x48a00000)`. **Las dos siguen dentro de la solicitud.**

El [búfer estático](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/drivers/misc/mediatek/sspm/sspm_reservedmem.c#L190-L205) usa el recurso `sspm_base` de 160 KiB. El árbol también declara cinco pares de recursos para buzones. El [mensaje de inicio](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/drivers/misc/mediatek/sspm/sspm_plt.c#L135-L147) comunica el primer bloque de DRAM compartida. La [respuesta](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/drivers/misc/mediatek/sspm/sspm_mbox.c#L84-L95) reutiliza el comienzo del mensaje y el [registro de eventos](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/drivers/misc/mediatek/sspm/sspm_logger_impl.c#L137-L151) usa el mismo canal. Leer el buzón después no bastaría para reconstruir el envío. Consultar [`sspm_alive`](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/drivers/misc/mediatek/sspm/sspm_plt.c#L49-L66) produciría tráfico nuevo.

La configuración F.72 habilita SMI y su extensión. Las [reglas públicas](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/drivers/misc/mediatek/smi/Makefile#L76-L95) no activan `SMI_SSPM` para esta combinación de plataforma y opciones. La [ruta que pide el bloque SMI](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/drivers/misc/mediatek/smi/smi_drv.c#L1371-L1396) depende de esa selección. Los 4 MiB de MET siguen en la tabla aunque las opciones de medición estén desactivadas. Nada de esto descarta accesos de firmware anteriores al controlador. Se mantienen excluidos los 4 608 KiB. [Reproducción sin acceso al teléfono](BUILD.md#alcance-de-los-bloques-de-sspm)

### Inicio del servicio de SSPM

El [contraste de tres secuencias históricas](../evidence/sspm-service-2026-12-24.json) exige el enlace con el reloj y cinco mensajes consecutivos del controlador, seguidos del modo de arranque. En dos intentos antiguos de Android en modo 0 que fallaron más tarde transcurrieron 26 y 27 µs entre los avisos de IPI disponible y servicio listo. La latencia propia del coprocesador queda sin medir. La secuencia de recovery en modo 2 carece de tiempos comparables. Su entrega desde LK coincide con la captura de un initrd de 332 556 bytes. El registro con la asignación en `0x9faf0000` corresponde a otro arranque.

La [configuración de esta familia de controladores](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/drivers/misc/mediatek/sspm/sspm_define.h#L19-L22) activa el servicio de plataforma. El [controlador para MT6779](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/drivers/misc/mediatek/sspm/sspm_mt6779.c#L60-L95) anuncia el servicio después de la inicialización de plataforma. La [rutina de inicialización](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/drivers/misc/mediatek/sspm/sspm_plt.c#L85-L156) envía la base y el tamaño del primer bloque y exige una respuesta distinta de cero. La [tabla de la imagen de fábrica](#tabla-de-memoria-compartida-de-sspm) asigna 1 048 832 bytes a ese bloque.

Los mensajes concuerdan con una inicialización satisfactoria. No muestran la respuesta cruda ni la dirección comunicada. En el perfil con `CONFIG_MTK_EMI=y` y sin `CONFIG_MTK_EMI_LEGACY`, la [ruta de la región compartida](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/drivers/misc/mediatek/sspm/sspm_reservedmem.c#L165-L171) y la [aplicación posterior de la protección](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/drivers/misc/mediatek/sspm/sspm_emi_mpu.c#L32-L63) son pasos distintos. La señal de servicio listo precede a ambos. Queda por demostrar el estado del acceso a DRAM antes del controlador y en la entrega nativa. El análisis solo lee archivos en la PC. [Reproducción](BUILD.md#propietarios-de-ram-baja-y-servicio-de-sspm)

### Orden de los avisos de EMI

El [análisis histórico de EMI](../evidence/emi-timeline-2026-12-24.json) contrasta el FDT original, dos árboles de recovery, seis marcadores del kernel F.72 y los tres registros históricos de [inicio de SSPM](#inicio-del-servicio-de-sspm). Los árboles de recovery añaden los dos límites de DRAM y los datos de los dos bancos. El analizador comprueba el enlace de la unidad de protección al controlador central, los tres desplazamientos del registro de diagnóstico, los 32 identificadores de región y los 16 dominios. Solo trabaja con archivos, sin acceder a registros del OPPO.

En cada secuencia se ve un aviso de la interrupción de protección de memoria, seguido de un informe de trabajo diferido con las mismas tres palabras. Se cuenta un aviso por secuencia. Las tres secuencias muestran los mismos valores. El registro de recovery permite ordenar los mensajes. Los dos arranques de Android, que fallaron después, permiten además calcular tiempos.

| Entre mensajes del kernel | Android A (µs) | Android B (µs) |
| --- | ---: | ---: |
| Servicio de SSPM listo → aviso de EMI | 125 046 | 129 709 |
| Entrada en el controlador de EMI → aviso | 60 | 60 |
| Aviso → anuncio de configuración de la región del procesador de aplicaciones | 924 091 | 899 075 |

En el [controlador de OPPO](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/drivers/memory/mediatek/emimpu.c#L298-L375) la rutina de interrupción lee las palabras descritas en el FDT y prepara un informe. La [inicialización del controlador](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/drivers/memory/mediatek/emimpu.c#L586-L622) prepara la región del procesador de aplicaciones y solicita la interrupción. El [aviso de configuración posterior](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/drivers/memory/mediatek/emimpu.c#L637-L676) se emite antes de comprobar que la estructura está disponible y de solicitar la protección. El texto por sí solo no confirma que la operación terminara.

Los tiempos corresponden al registro de mensajes. Se desconoce cuándo se originó la condición, qué dispositivo la causó y si afectó a alguno de los búferes. Esta evidencia procede del kernel original en arranques anteriores, sin ningún incidente atribuido a EDGE o SLOT. Las exclusiones se mantienen.

### Límite con SSMR reservado

La [cuenta por intervalos](../evidence/ram-budget-rank-2026-12-15.json) compara la [traza de recovery](#reservas-del-kernel-de-recovery-en-el-cph2205) con el [arranque del segundo banco](#segundo-banco-medido-en-el-cph2205). Son arranques distintos. El cálculo separa los intervalos por dirección física y presupone que se conservan las reservas indicadas. Cada fila añade exclusiones a la anterior. La última columna mide lo que faltaría para llegar a los 5 746 096 KiB de Android incluso si se pudiera aprovechar cada página restante sin coste para el firmware ni el kernel.

| Exclusiones acumuladas sobre 6 291 456 KiB | Máximo teórico en KiB | Déficit mínimo en KiB |
| --- | ---: | ---: |
| 136 904 KiB fijos `no-map` y 409 600 KiB de SSMR | 5 744 952 | 1 144 |
| Más los 516 KiB fijos sin `no-map` | 5 744 436 | 1 660 |
| Más las otras cinco solicitudes dinámicas | 5 709 044 | 37 052 |
| Más los 2 MiB del orden alternativo de Wi-Fi y conectividad | 5 706 996 | 39 100 |

El kernel de fábrica en recovery incluyó los 409 600 KiB de CMA en su `MemTotal`. El perfil EFI mantiene esa misma franja reservada para SSMR y Linux mide una CMA distinta de 65 536 KiB. **Ampliar el resto del mapa por sí solo no permite igualar la referencia.** Antes de considerar reutilizable la CMA de SSMR hace falta demostrar cómo el sistema coordina con su propietario la cesión y devolución de páginas. Los [ensayos con un consumidor virtual](#reserva-efi-y-ubicación-de-la-cma-en-el-mismo-arranque-virtual) muestran por qué una reserva EFI o la coincidencia del tamaño no bastan para demostrar esa relación.

**Qué quedaba fuera del perfil RANK antes de EDGE.** Las 40 extensiones del ensayo suman 4 095 968 KiB. La imagen y la memoria inicial ocupan otros 73 728 KiB. Al excluir estas direcciones, el resto del máximo de 5 706 996 KiB se reparte sin solapamiento.

| Grupo de direcciones | KiB |
| --- | ---: |
| Ocho intervalos históricos libres en LK y ordinarios en recovery por debajo de `0x80000000` | 564 800 |
| Dentro de la banda de SSPM, descontando las reservas observadas de SCP y SSPM | 515 520 |
| Prefijos de 30 franjas, descontando las separaciones | 182 400 |
| Separaciones de 64 KiB de esas franjas | 1 920 |
| Búferes de LK restantes, incluido espacio aún en uso por las imágenes de arranque | 256 512 |
| Reservas del kernel de recovery al llegar a 4 GiB y al final del segundo banco | 16 148 |
| **Total fuera de las extensiones, imagen y memoria inicial** | **1 537 300** |

Las primeras cuatro filas suman 1 264 640 KiB. Identificar esas páginas en las capturas no autoriza su escritura. Las últimas dos filas incluyen zonas que siguen protegidas, entre ellas el FDT. Los contadores de EFI muestran 240 KiB más en RAM baja y 2 124 KiB menos en RAM alta frente a las extensiones, imagen y memoria inicial. Estos saldos netos no identifican descriptores individuales. La diferencia con Android se comprueba así, en KiB.

```text
39 100 + 1 537 300 − 240 + 2 124 = 1 578 284  (Android − EFI)
         1 578 284 + 196 472 = 1 774 756  (Android − MemTotal de Linux)
```

### Páginas del kernel en los extremos del segundo banco

El [recuento de los 16 148 KiB](../evidence/ram-rank-edges-2026-12-15.json) procede del arranque de recovery de fábrica con traza inicial. El análisis se hizo en la PC. LK incluía ambos intervalos en sus bloques libres. En ese arranque los ocupó el kernel. Se cotejaron 254 operaciones de reserva y liberación con el árbol de recursos y el FDT, con el límite final de cada intervalo excluido.

| Intervalo | Páginas de 4 KiB | Bytes en uso | Bytes por redondeo |
| --- | ---: | ---: | ---: |
| `0xffff6000–0x100000000` | 10 | 38 208 | 2 752 |
| `0x1bf044000–0x1bffff000` | 4 027 | 16 490 892 | 3 700 |

Debajo de 4 GiB se solicitaron 1 344 bytes desde `__alloc_memory_core_early` y otros 4 096 y 32 768 bytes desde SWIOTLB. Por encima de SSMR destacan 8 MiB de `alloc_large_system_hash`, 4 MiB de `setup_log_buf` y 2 MiB de `pcpu_dfl_fc_alloc`. Para 220 páginas consecutivas se conoce el asignador `memblock_alloc_range_nid`. La traza no identifica a su consumidor final.

Se descontaron las tres páginas que se liberaron antes de contabilizar su siguiente uso. `sparse_index_alloc` recibió una y `swiotlb_init_with_tbl` recibió dos. Al redondear la unión de bytes vivos a páginas se reproducen exactamente los ocho recursos reservados. Ninguna de las 4 037 páginas quedó libre al final del recuento.

La página siguiente, `0x1bffff000–0x1c0000000`, pertenece a `dramc-rk1`. Está marcada `no-map` y ya se descuenta entre las reservas fijas. El registro permite distinguir las asignaciones del kernel de esa exclusión permanente. El perfil del teléfono sigue sin publicar las dos zonas estudiadas. [Reproducción](BUILD.md#cuenta-de-la-ram-restante-y-tabla-de-sspm)

### Tabla de memoria compartida de SSPM

En las copias de fábrica del CPH2205, `boot` y `recovery` contienen el mismo kernel. El [análisis de su configuración integrada y su tabla de ocho entradas](../evidence/sspm-layout-2026-12-15.json) identificó la variante de MT6779 con MET incluido. La tabla suma 5 300 224 bytes. Los 8 192 bytes de relleno se conservan dentro de los 5 184 KiB de la solicitud completa. Este relleno es independiente de los 8 KiB de ACPI de la franja alta.

En la traza del kernel original, la operación 36 retiró `[0x9faf0000, 0xa0000000)`, con el tamaño y la alineación de `reserve-memory-sspm_share`. El intervalo estaba libre en LK. El propietario fijo `SSPM-reserved` ocupa otro MiB en `[0x7fac0000, 0x7fbc0000)` desde antes de la entrega. Se conservaron ambos.

El código de referencia de OPPO [obtiene la base de la reserva dinámica](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/drivers/misc/mediatek/sspm/sspm_reservedmem.c#L71-L86), [define las ocho entradas](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/drivers/misc/mediatek/sspm/sspm_reservedmem_define_mt6779.h#L13-L54) e [inicializa las reservas antes del servicio de plataforma](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/drivers/misc/mediatek/sspm/sspm_mt6779.c#L65-L93). Durante esa inicialización [envía la dirección y tamaño del primer bloque y comprueba la respuesta](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/drivers/misc/mediatek/sspm/sspm_plt.c#L92-L156). La traza usada aquí acredita la reserva de Linux. La [secuencia histórica del servicio](#inicio-del-servicio-de-sspm) aporta evidencia indirecta del intercambio. Sigue pendiente determinar qué accede a la banda antes de que se inicie el controlador. [Reproducción en PC](BUILD.md#cuenta-de-la-ram-restante-y-tabla-de-sspm)

### Uso previsto de los 400 MiB de SSMR

**Evidencia del CPH2205.** El [análisis de fábrica](../evidence/ssmr-features-2026-12-15.json) cruza el kernel de `boot` y `recovery`, el árbol de dispositivos y 23 mensajes de cada uno de dos registros históricos de Android en modo 0. Ambos registros pertenecen a intentos de arranque que fallaron después de la inicialización observada. La captura de recovery con traza corresponde a otro arranque.

De las nueve funciones tabuladas, el perfil habilita dos. SVP solicita 256 MiB para video protegido y WFD indica 80 MiB para proyección inalámbrica. Se registraron 336 MiB en el escenario de video y cero en los otros cuatro escenarios. El controlador identificó la reserva dinámica de 400 MiB en `[0x1a6000000, 0x1bf000000)`. **Los 64 MiB de diferencia siguen dentro de la reserva.** La inicialización acredita la configuración. Queda por observar una solicitud de uso y la posterior devolución en el CPH2205.

El código publicado de OPPO permite contrastar el [cálculo de escenarios](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/drivers/misc/mediatek/trusted_mem/ssmr/memory_ssmr.c#L290-L339), la [asignación](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/drivers/misc/mediatek/trusted_mem/ssmr/memory_ssmr.c#L568-L633) y la [devolución](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/drivers/misc/mediatek/trusted_mem/ssmr/memory_ssmr.c#L691-L729). En el [gestor de la región](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/drivers/misc/mediatek/trusted_mem/region_mgr.c#L27-L104), el servicio de confianza interviene en la entrega y debe confirmar la liberación antes de devolver las páginas. En la placa se conserva el intervalo completo con tipo EFI reservado.

### Ciclos de asignación de CMA en QEMU

**Simulación con AAVMF y Linux ARM64 6.12.117.** Se hicieron [14 arranques](../evidence/ssmr-cycle-qemu-2026-12-15.json) para medir un área virtual de 400 MiB en la misma dirección. El invitado usó un árbol QEMU `virt` con ACPI desactivado. Su dispositivo sintético solo admite el área alta exacta. El experimento mide la asignación en Linux, sin transferencias de un periférico ni intervención de un servicio de confianza.

| Invitado | `MemTotal` con tipo EFI reservado | Con `EfiLoaderData` | Con memoria convencional | Diferencia útil |
| --- | ---: | ---: | ---: | ---: |
| 7 168 MiB y 2 CPU | 6 682 740 KiB | 7 091 540 KiB | 7 091 540 KiB | +408 800 KiB |
| 6 400 MiB y 8 CPU | 5 909 304 KiB | 6 318 104 KiB | 6 318 104 KiB | +408 800 KiB |

El tipo EFI reservado impidió la asignación del área alta. Quedaron 81 920 KiB de CMA por otras áreas del invitado. Con `EfiLoaderData` la asignación de firmware cubrió el intervalo hasta la salida de los servicios de arranque. Linux creó el área alta, igual que en el control con memoria convencional. El total de CMA subió a 491 520 KiB. La diferencia útil de **399,2 MiB** se limita a la simulación.

- Se pidieron dos búferes simultáneos de 256 y 80 MiB en dos rondas. Se escribió y leyó una palabra por página en 86 016 páginas, se verificó el enlace del controlador y se comprobó la devolución en orden inverso. Otro arranque invirtió el orden de las solicitudes.
- En el caso de fallo deliberado tras la primera solicitud se observó la devolución automática de los 256 MiB en ambas rondas. La tercera ronda de cada caso válido, incluido el de fallo deliberado, consiguió de nuevo los 400 MiB contiguos en la dirección original y verificó las 102 400 páginas con el mismo muestreo.
- La reserva permanente, un enlace al área baja o la ausencia de enlace impidieron la adquisición en las tres rondas.

En la primera ronda con `EfiLoaderData` y dos CPU, `CmaFree` pasó de 488 448 a 144 384 KiB y luego a 474 984 KiB. El kernel informa un [contador global](https://github.com/gregkh/linux/blob/v6.12.117/fs/proc/meminfo.c#L143-L146) y gestiona la [liberación dentro de cada área](https://github.com/gregkh/linux/blob/v6.12.117/mm/cma.c#L518-L546). La prueba de reutilización fue volver a adquirir el intervalo completo. El cambio del contador por sí solo no identifica al consumidor de las demás páginas. [Cómo reproducir la prueba](BUILD.md#escenarios-de-video-y-ciclos-de-cma)

### Segundo banco y dos reservas temporales en PC

El perfil experimental `sd-linux-rank-lab` conserva los [controles del ensayo de 96 MiB](#linux-con-los-96-mib-altos-en-el-cph2205). Su única ampliación de RAM es el intervalo `[0xc0000000, 0xd0000000)`. El plan de SEC suma 4 095 968 KiB en 40 intervalos. Ese total describe los intervalos adicionales de SEC y no equivale a `MemTotal`.

1. SEC verifica las etiquetas de recovery y exige el bloque libre exacto en el banco 1 después de descontar los propietarios. Comprueba el tamaño, el límite y los consumidores de las seis solicitudes dinámicas. Sólo admite el antiguo `alloc-range` de SSMR con la geometría observada y una única referencia desde `/ssmr`. Los 400 MiB de SSMR siguen reservados en su ubicación alta.
2. SEC mantiene dos asignaciones con nombre de tipo `EfiLoaderData`. BDS contrasta sus límites y propietario con los HOB, el mapa EFI, GCD y la traducción de direcciones. Comprueba dos patrones dependientes de la dirección en 310 + 256 + 96 MiB. Mantiene los dos bloques nuevos ocupados mientras instala ACPI y carga el ejecutable desde la microSD.
3. Antes de soltar ninguna reserva, BDS vuelve a leer todas sus palabras tras la operación de caché. Exige que se conserve el segundo patrón y confirma el estado de ambos intervalos tras cada liberación. Si falla un control, se cancela la entrega a Linux. Un barrido de memoria no prueba la inactividad futura de un periférico.

La prueba con el árbol capturado y los casos sintéticos rechazó un bloque recortado o dividido, una exclusión de un byte y un consumidor adicional. En dos configuraciones de QEMU se confirmó el ciclo de asignación y liberación. Se rechazaron el propietario incorrecto, los límites alterados, una intrusión de ACPI, una palabra modificada y la reutilización de la prueba.

| Incremento frente al control virtual | EFI bajo | EFI alto | `MemTotal` con 6 400 MiB | `MemTotal` con 7 168 MiB |
| --- | ---: | ---: | ---: | ---: |
| 128 MiB | 131 072 KiB | 0 | 130 808 KiB | 130 816 KiB |
| 256 MiB | 262 144 KiB | 0 | 261 632 KiB | 261 632 KiB |

Los [doce arranques de Linux en QEMU](../evidence/linux-rank-qemu-2026-12-15.json) usaron AAVMF con 2 y 8 CPU virtuales, `maxcpus=1` y los mismos cuatro binarios. Las cuatro comparaciones mantuvieron intactos los 96 MiB altos y cerraron con residuo cero. El aumento de **255,5 MiB** corresponde a la simulación. [Resultado en la placa](#segundo-banco-medido-en-el-cph2205)

La compilación ARM64 produjo un FD de 8 MiB con SHA-256 `3d84f4765a325a22313ca403ab534367665634c87c54834eb64afe6f40897fcf`. El [análisis de pila](../scripts/check_sec_stack.py) incluyó las llamadas a los visitantes de nodos y de propiedades. Calculó un máximo de 13 536 bytes de los 16 384 disponibles en SEC. Dos reconstrucciones independientes de los archivos de diagnóstico dieron las mismas huellas. El empaquetado verificó el transporte, el pie AVB con algoritmo `NONE` y el hash de la imagen. El candidato carece de firma del fabricante. [Reproducción en PC](BUILD.md#ensayo-de-los-primeros-256-mib-del-segundo-banco)

### Primeros 256 MiB del segundo banco

La [revisión de la captura de recovery](../evidence/second-rank-review-2026-12-15.json) del CPH2205 separa la petición de memoria de SSMR de la dirección en la que Linux la atendió. En `[0xc0000000, 0xd0000000)` coinciden un bloque libre exacto de LK y RAM de sistema sin recursos hijos en el árbol de Linux. El intervalo queda por debajo de 4 GiB aunque corresponde al segundo banco.

* Las imágenes originales de boot, recovery y las dos copias de LK contienen el mismo árbol inicial. En él, el nodo reutilizable de SSMR pide 256 MiB con `size` y conserva una propiedad singular `alloc-range` de 256 MiB. Carece de `reg`. Entre las seis peticiones dinámicas, el único cambio observado al comparar con el árbol entregado al kernel fue el aumento de `size` a 400 MiB.
* El [asignador de referencia de OPPO](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/drivers/of/of_reserved_mem.c#L138-L169) consulta `alloc-ranges` en plural. La cadena singular terminada en cero aparece sólo en la tabla de cadenas del árbol dentro de cada LK y no se encontró en el kernel original descomprimido. La búsqueda literal por sí sola no demuestra qué ejecutó la placa.
* La operación 33 de la [traza de recovery](#reservas-del-kernel-de-recovery-en-el-cph2205) reservó los 400 MiB en `[0x1a6000000, 0x1bf000000)`. Ninguna de las otras cinco peticiones puede superar `0xc0000000` y ninguna de las 287 operaciones registradas reservó, liberó ni retiró páginas de los 256 MiB. Se comprobaron las huellas de los cuatro archivos de la captura.

Es evidencia de un arranque de recovery. Este análisis no concede permiso de escritura a EDK2. Un ensayo del segundo banco requiere repetir las comprobaciones de propiedad en ese arranque, preservar SSMR y los demás propietarios, y verificar cada página del candidato antes de entregarla al SO.

### Linux con los 96 MiB altos en el CPH2205

El 15 de diciembre de 2026, el OPPO arrancó desde microSD con el perfil alto V2, el mismo kernel e initramfs de la prueba anterior y `maxcpus=1`. La [pantalla de EDK2](../evidence/linux-high-v2-cph2205-2026-12-15.json) registró `RAM HIGH PASS` con 317 440 KiB bajos, 98 304 KiB altos y 0 KiB ocupados. La lectura de vuelta de ACPI pasó con el RSDP en `0x19f719000`, por debajo de `0x1a0000000`. La [pantalla de Linux](../evidence/linux-high-accounting-cph2205-2026-12-15.txt) permite comparar la memoria del mismo arranque con el [control de 31 franjas](../evidence/linux-ram-accounting-cph2205-2026-12-14.txt).

| Medida en KiB | 31 franjas | 31 franjas y 96 MiB altos | Cambio |
| --- | ---: | ---: | ---: |
| EFI general bajo 4 GiB | 1 187 776 | 1 187 776 | 0 |
| EFI general desde 4 GiB | 2 619 588 | 2 717 892 | +98 304 |
| EFI general total | 3 807 364 | 3 905 668 | +98 304 |
| RAM presente en Linux | 3 946 908 | 4 045 212 | +98 304 |
| Reserva al arrancar | 332 632 | 334 872 | +2 240 |
| Liberada tras el inicio | 3 464 | 3 464 | 0 |
| **Linux `MemTotal`** | **3 617 740** | **3 713 804** | **+96 064** |

La suma `4 045 212 − 334 872 + 328 + 3 136` explica exactamente el total. La ganancia útil fue de **93,8125 MiB**. La reserva inicial creció 2 048 KiB más que en el ensayo virtual de 98 112 KiB de ganancia. La pantalla no desglosa qué asignación causó esa diferencia. CMA y SWIOTLB conservaron 65 536 KiB cada uno. SSMR mantuvo sus 409 600 KiB y SSPM su MiB fijo. `BAND`, `PREFIX`, `SPLIT` y `REACH` quedaron a cero.

**Dos páginas pendientes de clasificar.** La cantidad global de EFI creció en 98 304 KiB, pero el solapamiento con `[0x1a0000000, 0x1a6000000)` que Linux contó como RAM general fue de 98 296 KiB. `HELD 0` indica que tampoco encontró páginas de tipo reservado sin el atributo de runtime en esa franja. La diferencia de 8 KiB queda fuera de ambos contadores. La lista de descriptores puede cambiar entre `StartImage` y la salida de los servicios de arranque. Hace falta identificar el tipo y los atributos de esas dos páginas para explicar la diferencia local. Los 8 KiB no se suman al total ni se descuentan otra vez. La comprobación estricta `--high` sigue rechazando esta cobertura parcial. [Reproducir la comparación](BUILD.md#medición-de-la-franja-alta-en-el-teléfono). La [prueba posterior del segundo banco](#segundo-banco-medido-en-el-cph2205) reprodujo la diferencia y registró el tipo.

**Regreso a Android.** Fastboot confirmó la escritura del recovery original cotejado por SHA-256 y se comprobó el inicio completo de ColorOS F.72 con 100 % de batería. Se retiraron los dos archivos temporales de la microSD después de comprobar sus huellas y la del cargador preexistente. ADB no permitió una lectura independiente de la partición. Esta prueba mide un arranque del perfil de laboratorio. Quedan pendientes la repetición y la estabilidad con carga prolongada.

### Reserva alta durante la carga de Linux

El FD ARM64 de esta compilación ocupa 8 MiB. Su SHA-256 es `494403d085d8b546a4b9393c7e32d163fceeaae3492a00d7f76d2cb922bee6aa`. El análisis estático de SEC volvió a dar un máximo de 11 888 bytes sobre 16 384. Se verificaron el transporte de la imagen y la correspondencia exacta con el FD. El algoritmo AVB es `NONE`.

El perfil `sd-linux-high-lab` con la marca de BDS `OPPO_BDS_LINUX_HIGH_PIN_V2` conserva los 96 MiB en `EfiLoaderData` después de probar los patrones. Las 31 franjas bajas se liberan al acabar el barrido. La publicación de ACPI, las notificaciones de `EndOfDxe` y `ReadyToBoot` y la carga de la imagen ocurren mientras la reserva alta sigue ocupada. El inspector exige la marca V2 para evitar repetir por error el primer ensayo.

BDS revisa el mapa antes y después de `LoadImage`. Sólo puede liberar los 96 MiB una vez, con la misma tabla del sistema que pasó la verificación. Vuelve a comprobar el HOB de asignación, la cobertura de GCD, los atributos y la traducción página por página. Comprueba después los 24 576 marcos como memoria convencional, y las reservas de la placa, sin asignar memoria de la zona recién liberada. Si algo falla, descarga la imagen y omite `StartImage`. Cuando BDS recupera el control solicita un reinicio después de un minuto para dejar visible el diagnóstico. El temporizador de 1 800 segundos sigue cubriendo el proceso de lectura.

**Pruebas en PC.** El ensayo de la ruta de arranque cubrió 252 escenarios de control y 140 del perfil alto, entre ellos la espera de 600 intervalos de 100 ms tras un retorno. El de carga desde la microSD cubrió 130 y 141 escenarios respectivamente. Rechazó la última página como `EfiACPIReclaimMemory` tanto antes como después de la carga y comprobó que un fallo al liberar la reserva impide arrancar la imagen.

**Pruebas en AAVMF.** En QEMU con 6 144 y 6 208 MiB y ocho CPU virtuales, la asignación explícita de la última página alta para ACPI falló mientras seguía retenida. Una nueva solicitud limitada a la parte superior del intervalo obtuvo una página más baja. Su palabra de control sobrevivió al ensayo. Un cambio de propietario en la copia de los HOB invalidó el permiso de liberación. Fue necesario repetir el barrido antes de liberar los 96 MiB y reasignarlos completos. El ensayo rechazó también una segunda liberación.

### Barrido alto en el CPH2205

El 15 de diciembre de 2026 se ejecutó el [primer perfil de 96 MiB](../evidence/linux-high-cph2205-2026-12-15.json) con la microSD de pruebas. La pantalla indicó `RAM HIGH PASS`. El plan sumó 415 744 KiB, con 317 440 KiB verificados por debajo de 4 GiB, 98 304 KiB por encima y 0 KiB ocupados. En ese mismo arranque pasaron las comprobaciones de perfil de recovery y consumidores de SEC. El resultado acredita el barrido de las páginas verificadas. Las solicitudes de los coprocesadores continúan excluidas.

Al terminar el barrido se liberó la franja alta. ACPI publicó una tabla con `RSDP=1A5FFF000` y lectura de vuelta correcta. La página `[0x1a5fff000, 0x1a6000000)` es la última de los 96 MiB. La comprobación de ACPI exige `EfiACPIReclaimMemory` para esa página. El verificador de entrega sólo admite RAM general en los 96 MiB completos. Tras leer la cabecera de Linux de 4 096 bytes y recibir `ReadyToBoot`, BDS indicó `LINUX TAIL EFI MAP REJECTED BEFORE LOADIMAGE ACCESS DENIED`. La [prueba de mapa](../scripts/test_sd_read.c) reprodujo ese rechazo cambiando sólo el tipo de la última página de la franja.

El primer intento se detuvo antes de Linux. La [segunda versión](#reserva-alta-durante-la-carga-de-linux) mantiene la franja ocupada hasta terminar las asignaciones de las tablas y la carga de la imagen. Se conserva la exclusión de las páginas ACPI al contar RAM general. El [resultado de V2](#linux-con-los-96-mib-altos-en-el-cph2205) incluye la medición de Linux.

Fastboot confirmó la escritura del respaldo de recovery previamente verificado. Android F.72 completó el arranque y se retiraron los dos archivos temporales de la microSD después de comprobar sus huellas. El cargador de respaldo de la tarjeta conservó su SHA-256. ADB no permitió una lectura independiente de la partición.

### Prueba virtual de los 96 MiB con reserva temporal

El 15 de diciembre de 2026 se compiló el perfil opcional `sd-linux-high-lab` para el CPH2205. El intervalo `[0x1a0000000, 0x1a6000000)` corresponde a los metadatos de páginas que el kernel de recovery solicita en su propio arranque. Antes de incluirlo, SEC comprueba el perfil de LK, los consumidores, las seis solicitudes dinámicas y las 38 extensiones del control. Con el FDT capturado en recovery, el plan pasa de 3 735 520 a 3 833 824 KiB adicionales en 39 extensiones. Los 400 MiB de SSMR siguen separados.

SEC crea un HOB de recurso y una asignación con nombre de tipo `EfiLoaderData` para los 96 MiB completos. BDS comprueba quién los posee, que las 31 franjas estén libres, que la caché sea WB, que los descriptores de GCD y EFI coincidan y que cada página admita escritura por identidad. Comprueba también las exclusiones de SSPM y SSMR. Con todos los intervalos retenidos escribe y verifica dos patrones complementarios, distintos para cada dirección, con limpieza e invalidación de caché. En la primera versión se liberó la reserva alta después de verificar los patrones y liberar las franjas. Se exigió memoria convencional antes de iniciar el flujo de carga de Linux. Si falla la comprobación, se detiene el ensayo.

| Comprobación en PC | Resultado |
| --- | --- |
| Pila de entrada SEC, estimación estática hasta el cambio de pila | Al suprimir dos copias del plan pasó de 15 120 a 11 888 bytes sobre 16 384. Quedan 4 496 bytes de margen en ese análisis. |
| FD ARM64, 8 MiB | SHA-256 `179244d8adaf5b7ae1e488bf9463ce7d02dcaf0fed80b82456fa4a6429369121`. El transporte se descomprimió y comparó byte a byte. AVB con algoritmo `NONE`, sin firma OEM. |
| QEMU virt, 8 CPU, 6 144 y 6 208 MiB | El ensayo con AAVMF y una copia de sus HOB rechazó cuatro descripciones defectuosas sin alterar las palabras de control. Con una descripción válida pasó el barrido de 317 440 KiB bajos y 98 304 KiB altos, la liberación y una nueva asignación. |
| QEMU virt, Linux 6.12.117, 6 400 y 7 168 MiB, 2 y 8 CPU virtuales | [Doce lecturas con los mismos cuatro archivos](../evidence/linux-high-qemu-2026-12-15.json). Al entregar 48 y 96 MiB, EFI alta aumentó 49 152 y 98 304 KiB. Linux ganó 49 056 y 98 112 KiB respectivamente. EFI baja quedó constante y el residuo fue cero en cada lectura. |

En QEMU se ejercitó el código del barrido bajo AAVMF. El [barrido físico](#barrido-alto-en-el-cph2205) comprobó la reserva de SEC. Falta medir el mapa final en Linux. En las comparaciones de Linux se usó `maxcpus=1`. AAVMF presenta la banda de 512 MiB de SSPM como reservada y el control físico la omite. La comparación pertinente entre ambas plataformas es el cambio de cada una respecto a su control. [Reproducción en PC](BUILD.md#ensayo-de-96-mib-con-reserva-temporal)

### Reservas del kernel de recovery en el CPH2205

**Ejecución física del 15 de diciembre de 2026.** El kernel del recovery F.72 arrancó con un initramfs mínimo propio, sin montar los datos del usuario. En dos arranques se obtuvieron **5 956 240 KiB** en `MemTotal` y **409 600 KiB** en `CmaTotal`. La primera captura solo conservó tres mensajes y permitió reconocer el consumidor de SSMR. Tras corregir el [filtro de prefijos](RECOVERY_DIAGNOSTICS.md#traza-opcional-de-memoria), la segunda conservó 332 mensajes de una secuencia continua del 0 al 5 692. Una transferencia falló al delimitar la trama. El reintento en el mismo arranque completó la verificación de los seis archivos por SHA-256.

**Atribución de la reserva alta.** La petición 272 de `sparse_buffer_init` solicitó 100 663 296 bytes con alineación de 4 KiB. La reserva 273 cubrió `[0x1a0000000, 0x1a6000000)`. El [código de referencia](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/mm/sparse.c#L374-L443) explica la geometría de las seis secciones. La petición 380 de `alloc_large_system_hash` y su reserva 381 explican los 4 MiB contiguos por debajo. Junto con SSMR, los tres intervalos aparecen como un único recurso de 500 MiB en `/proc/iomem`. Las reservas y liberaciones altas se reprodujeron por bytes antes de redondear la unión final a páginas. El segundo conjunto reservado cubre 16 108 KiB por encima de SSMR. La última página de DRAM queda excluida por el árbol de dispositivo.

**Seis solicitudes en el mismo arranque.** De 720 órdenes de asignación se obtuvieron dos disposiciones distintas. Una coincide con el árbol de recursos. Para cada intervalo se exigió además una operación exacta de `early_init_dt_alloc_reserved_memory_arch`. Los extremos finales son exclusivos.

| Solicitud | Inicio | Fin | Operación | Registro |
|---|---|---|---|---:|
| SCP | `0x8f000000` | `0x8f380000` | `remove` | 26 |
| Wi-Fi | `0xbf000000` | `0xbf600000` | `remove` | 27 |
| Conectividad | `0xbe000000` | `0xbe400000` | `remove` | 30 |
| ADSP | `0x7e800000` | `0x7f800000` | `remove` | 31 |
| CMA de SSMR | `0x1a6000000` | `0x1bf000000` | `reserve` | 33 |
| Memoria compartida de SSPM | `0x9faf0000` | `0xa0000000` | `remove` | 36 |

El registro 34 confirma la creación de la CMA. Los registros 1 618 y 1 619 y la referencia al nodo en el FDT vinculan esa zona a SSMR. La memoria compartida de SSPM y su reserva fija de 1 MiB en `0x7fac0000` se mantienen separadas.

**Balance del recovery en KiB.** Los 6 291 456 instalados menos 172 296 excluidos por el árbol de dispositivo dan 6 119 160 presentes. El [contador inicial de Linux](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/mm/page_alloc.c#L6997-L7015) reparte ese total entre 5 544 716 disponibles, 164 844 reservados y 409 600 de CMA. La predicción después de [liberar memoria de inicio](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/arch/arm64/mm/init.c#L596-L618) es `6 119 160 − 164 844 + 1 600 + 324 = 5 956 240`. La CMA ya está incluida. El tamaño de la sección de inicio procede del registro 393. La liberación del initrd en el 1 383 coincide con los límites del FDT y cubre 324 KiB de páginas completas. La predicción coincide con `MemTotal` sin medir por separado la liberación de la sección de inicio.

**Restauración y alcance.** Fastboot confirmó la escritura del recovery original verificado y se comprobó el regreso completo a ColorOS F.72 con 100 % de batería. El recovery presente antes de la prueba podía estar personalizado. ADB carecía de permiso para leer la partición antes o después. ColorOS dio 5 746 100 KiB antes y después de la prueba. El resultado anterior de Linux por EFI sigue en 3 617 740 KiB. La traza del recovery identifica asignaciones de su kernel y deja pendiente la comprobación de propietarios y posibles accesos DMA en la ruta nativa.

[Resumen público de la segunda captura](../evidence/linux-recovery-ram-cph2205-2026-12-15.json) · [Validación sin teléfono](BUILD.md#análisis-de-la-traza-del-recovery)

### Traza de la reserva en Linux 4.19.191

**Solo QEMU, 14 de diciembre de 2026.** Se arrancó un kernel de [Linux 4.19.191](https://cdn.kernel.org/pub/linux/kernel/v4.x/sha256sums.asc) compilado sin parches para ARM64. La máquina `virt` tenía 6 GiB desde `0x40000000`, ocho CPU en línea, GICv3, una página final excluida y una CMA reutilizable de 400 MiB con alineación de 16 MiB. El arranque fue directo, sin discos, EDK2 ni controladores de OPPO. La CMA reproduce la geometría de la reserva. No reproduce la actividad de SSMR.

| Caso virtual | Inicio del bloque de 96 MiB | Inicio de CMA | MemTotal en KiB | KiB adicionales en el mismo recurso reservado |
| --- | --- | --- | ---: | ---: |
| Registro de 4 MiB | `0x1a0000000` | `0x1a6000000` | 6 173 128 | 4 096 |
| Registro predeterminado | `0x1a0000000` | `0x1a6000000` | 6 177 224 | 0 |
| Sin traza | Sin atribución | Sin atribución por la traza | 6 177 224 | Sin atribución |
| Exclusión superior ampliada en 16 MiB y registro de 4 MiB | `0x19f000000` | `0x1a5000000` | 6 156 744 | 4 096 |

En los tres casos con `memblock=debug`, el registro 35 atribuyó a `sparse_init_nid` una solicitud de 100 663 296 bytes con alineación de 4 KiB. El registro 36 confirmó la reserva exacta. El árbol de recursos abarcaba las dos asignaciones y, en dos casos, 4 MiB contiguos adicionales. El analizador solo atribuye a la petición de `sparse_init_nid` sus 96 MiB. Al mover el límite alto, ambos comienzos se desplazaron los 16 MiB previstos. Sin el nombre del solicitante, el analizador rechazó la identificación aunque la geometría coincidía. Los cuatro arranques dieron `CmaTotal = 409 600 KiB`.

El [código de referencia de OPPO para `sparse_init_nid`](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/mm/sparse.c#L374-L443) y los registros de [petición](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/mm/memblock.c#L1315-L1328) y [reserva](https://github.com/oppo-source/android_kernel_oppo_mt6779/blob/235dfa346382bc864a73f37d2753cd491a072570/mm/memblock.c#L722-L730) orientan la comprobación. Tras la confirmación en el CPH2205, el inventario de LK y los posibles accesos de hardware requieren comprobaciones independientes antes de usar las páginas. **RAM añadida al mapa del teléfono en esta prueba, 0 KiB.**

[Reproducción en PC](BUILD.md#traza-virtual-de-memoria-dispersa) · [Contadores y huellas de los cuatro arranques](../evidence/linux-sparse-trace-qemu-2026-12-14.json) · [Límites de la captura privada](RECOVERY_DIAGNOSTICS.md#traza-opcional-de-memoria)

### Simulación de 28 y 63 intervalos en RAM baja

**Capacidad del plan.** La estructura admite 101 intervalos de RAM adicional y mantiene el límite independiente de 64 reservas de arranque. El ensayo en PC y en QEMU de espacio de usuario AArch64 exige el control exacto de 38 extensiones, con 3 735 520 KiB adicionales. Al incorporar 28 o 63 intervalos se obtienen 66 o 101 entradas ordenadas con 3 878 824 o 4 057 892 KiB respectivamente. Estas sumas excluyen la memoria inicial de EDK2. La prueba rechaza el desplazamiento de una sola página en cualquiera de las 38 extensiones. Con una tabla de LK fragmentada, el planificador acepta 101 entradas y rechaza la entrada 102 sin modificar la salida anterior.

**Pila y tabla de SEC.** El análisis estático del código AArch64 compilado dio los siguientes máximos para las rutas revisadas hasta el cambio de pila. Incluyen los 64 bytes de la entrada. El cálculo supone el convenio de llamadas de esta compilación, los visitantes permitidos y las protecciones de recursión de depuración. Excluye los manejadores asíncronos y el código posterior al cambio de pila.

| Perfil | Bytes de los 16 384 iniciales | Margen en bytes |
| --- | ---: | ---: |
| `lk-memory-probe` | 11 488 | 4 896 |
| `ram-tail-lab` | 11 696 | 4 688 |
| `sd-linux-tail-lab` | 11 856 | 4 528 |

En la pila posterior de 64 KiB, `ContinueBoot` dispone de 179 descriptores de 32 bytes. Caben hasta 65 protecciones, 101 intervalos adicionales, la imagen, la memoria inicial, el framebuffer, tres regiones del GIC y del temporizador de vigilancia, seis regiones de SD y el terminador. La revisión comprueba capacidad. Queda pendiente verificar en la placa la construcción efectiva de tablas para un mapa más amplio.

**Barrido en QEMU con AAVMF.** En máquinas de 6 144 y 6 208 MiB se probaron dos patrones sobre los 63 intervalos. Se conservaron 34 páginas de control completas, una en cada separación, una en el prefijo excluido, una al comienzo del hueco histórico de SSPM y una ocupada dentro del primer intervalo. Esta última explica que se verificaran y liberaran 322 368 de 322 372 KiB. El ensayo rechazó una separación invadida y un plan incompleto. Los perfiles nativos excluyen tanto el código de unión experimental como el de barrido de estas páginas.

**Linux en QEMU con AAVMF, 7 168 MiB.** El mismo kernel, initramfs y ejecutable EFI se usaron en los tres arranques. Un argumento seleccionó qué páginas conservar de los 512 MiB. La aplicación cotejó cada descriptor de esa zona con los intervalos calculados antes de volver a la Shell. Las separaciones de 4 KiB usaron `EfiUnusableMemory` sólo en la máquina virtual porque AAVMF redondea las asignaciones de `EfiReservedMemoryType` a 64 KiB. Los demás huecos usaron `EfiReservedMemoryType`.

| Escenario virtual | EFI baja (KiB) | EFI alta (KiB) | Total EFI (KiB) | MemTotal (KiB) | Ganancia de MemTotal (KiB) |
| --- | ---: | ---: | ---: | ---: | ---: |
| Zona completa excluida | 2 618 432 | 3 775 976 | 6 394 408 | 6 153 400 | 0 |
| 28 intervalos | 2 761 736 | 3 775 976 | 6 537 712 | 6 296 420 | 143 020 |
| 63 intervalos | 2 940 804 | 3 775 972 | 6 716 776 | 6 475 128 | 321 728 |

La RAM baja de EFI aumentó exactamente 143 304 y 322 372 KiB. En el último caso EFI alta disminuyó 4 KiB por una causa aún sin determinar. Es una medición separada del barrido con la página ocupada. Los tres arranques terminaron en reinicio con `CMA` de 65 536 KiB, `SSMR RESERVED` de 409 600 KiB, `TAIL EFI` de 317 440 KiB y `CMA REACH UNION` de cero. Estos dos últimos contadores se refieren a las 31 franjas del control físico. La máquina virtual carece del SSPM del teléfono. Su resultado no acredita la disponibilidad de las páginas candidatas en el CPH2205. [Reproducción](BUILD.md#simulación-de-la-zona-de-sspm)

**Control con 6 400 MiB virtuales.** Linux midió 5 380 792 KiB con la zona excluida, 5 523 812 KiB con 28 intervalos y 5 702 520 KiB con 63. Las ganancias respectivas de 143 020 y 321 728 KiB coincidieron con las de la máquina de 7 168 MiB. La diferencia de una página de RAM alta en el conjunto completo también se repitió.

**Contadores de SSPM.** Los seis arranques reservaron también el MiB fijo de SSPM. Linux mostró 1 024 KiB en `SSPM FIXED` y 524 288 KiB en `SSPM BAND`. AAVMF conserva descriptores incluso en las zonas excluidas. El control de 7 168 MiB sin la opción `--compare-split-band` mostró 0 y 524 288 KiB respectivamente, con 6 677 688 KiB en `MemTotal`. Las ganancias de ambos grupos siguen iguales a las de la [comparación previa sin ese MiB reservado](https://github.com/h0nda1337/oppo-reno5-lite-cph2205-edk2-uefi/commit/eacb706ac3f0fd93a6c84d1ef5fc306dc505652d).

**Pruebas negativas en PC.** El comprobador aceptó los tres mapas en orden ascendente y descendente. Rechazó los 31 desplazamientos individuales de una página de separación incluso cuando el total seguía siendo correcto. También detectó descriptores duplicados, ausentes o desbordados, memoria sin caché de escritura diferida y páginas marcadas como runtime, de uso específico o persistentes.

### Ampliación de 30 franjas en QEMU

**Cálculo sobre la captura de recovery.** Cada una de las [31 franjas verificadas en el teléfono](#entrega-de-las-31-franjas-a-linux) ocupa los últimos 10 MiB de un bloque de 16 MiB. El nuevo modelo conserva los primeros 6 MiB completos en `0xbe000000` y `0xbf000000` para cubrir ambos órdenes de las reservas históricas de conectividad y Wi-Fi. En los primeros 30 bloques, desde `0xa0000000`, mantiene excluidos los primeros 64 KiB de cada bloque y estudia los 6 080 KiB siguientes. Esto añade 182 400 KiB a los 317 440 KiB de las franjas originales.

El cálculo permite a las seis solicitudes dinámicas ocupar incluso los demás huecos del mapa para sobreestimar su alcance. Con las exclusiones anteriores, ninguna colocación admisible alcanza los 499 840 KiB estudiados. Al retirar por separado cada exclusión de 64 KiB, Wi-Fi vuelve a alcanzar los 6 080 KiB correspondientes. El análisis exige las etiquetas de recovery y módem, los propietarios históricos, la reserva alta de SSMR y los tamaños, ventanas y alineaciones de la captura. Sólo acota solicitudes futuras que respeten esas condiciones. Sigue pendiente descartar accesos del módem, conectividad, Wi-Fi y coprocesadores que puedan haberse iniciado antes.

**Simulación con Linux 6.12.117 ARM64.** El control nuevo retiene 32 prefijos de 6 MiB y toda la banda baja de SSPM. El segundo mapa amplía las primeras 30 franjas. El tercero añade a esa ampliación los [63 intervalos de la banda baja](#simulación-de-28-y-63-intervalos-en-ram-baja). El control anterior con `--compare-split-band` reservaba una página por bloque en las 31 franjas, redondeada por AAVMF a 64 KiB. Por eso cada serie se compara con su propio control.

| RAM virtual (MiB) | Mapa | EFI baja (KiB) | EFI alta (KiB) | Total EFI (KiB) | Reserva inicial (KiB) | MemTotal (KiB) | Ganancia de MemTotal (KiB) |
| ---: | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 6 400 | Control | 2 423 808 | 2 989 544 | 5 413 352 | 1 370 512 | 5 186 552 | 0 |
| 6 400 | Ampliado | 2 606 208 | 2 989 544 | 5 595 752 | 1 188 472 | 5 368 592 | 182 040 |
| 6 400 | Combinado | 2 928 580 | 2 989 540 | 5 918 120 | 866 744 | 5 690 320 | 503 768 |
| 7 168 | Control | 2 423 808 | 3 775 976 | 6 199 784 | 1 384 336 | 5 959 160 | 0 |
| 7 168 | Ampliado | 2 606 208 | 3 775 976 | 6 382 184 | 1 202 296 | 6 141 200 | 182 040 |
| 7 168 | Combinado | 2 928 580 | 3 775 972 | 6 704 552 | 880 568 | 6 462 928 | 503 768 |

Los seis arranques verificaron la pantalla y el reinicio con los mismos SHA-256 para AAVMF, el kernel, el initramfs y la aplicación que reserva páginas. EFI baja ganó 182 400 y 504 772 KiB. El mapa combinado volvió a perder una página de 4 KiB en EFI alta por una causa aún sin identificar. El resultado de 503 768 KiB de Linux ya incluye el efecto de las dos ampliaciones. El OPPO conserva el perfil de 31 franjas. La simulación no acredita que se puedan utilizar las páginas adicionales en la placa.

**Qué miden los contadores.** En los seis casos se mantuvieron 409 600 KiB de SSMR, 1 024 KiB de SSPM fijo, 524 288 KiB con descriptor dentro de la banda, 317 440 KiB de franjas originales y cero KiB de alcance de la CMA sobre ellas. Tanto CMA como SWIOTLB midieron 65 536 KiB cada uno. `PREFIX` y `SPLIT` cuentan sólo los solapamientos con RAM general de EFI en los dos conjuntos adicionales. El programa contrasta los [totales por zona](https://github.com/torvalds/linux/blob/v6.12/mm/vmstat.c#L1628-L1675) con las páginas presentes del registro de arranque y el `MemTotal` de `/proc/meminfo`.

En esta versión, la [reserva inicial de Linux](https://github.com/gregkh/linux/blob/v6.12.117/mm/mm_init.c#L2465-L2476) se calcula descontando la CMA. El [área de SWIOTLB](https://github.com/torvalds/linux/blob/v6.12/kernel/dma/swiotlb.c#L211-L221) se registra por separado para evitar descontarla dos veces. En cada arranque la diferencia entre `MemTotal` y `PRESENT − BOOT RESERVED + FREED INITRD + FREED INIT` fue cero, con liberaciones de 328 y 3 136 KiB. En el control de 6 400 MiB, por ejemplo, 6 553 600 − 1 370 512 + 328 + 3 136 = 5 186 552 KiB. Las páginas presentes incluyen reservas, por lo que sustituirlas por el total EFI daría una cuenta incorrecta. El [control en el teléfono](#cuenta-de-ram-en-el-cph2205) también cerró con residuo cero. [Reproducción](BUILD.md#contadores-de-linux-y-ampliación-virtual-de-las-franjas)

### Recursos de placa que condicionan los controladores

* **UFS.** El FDT del equipo identifica `mediatek,mt8183-ufshci` en `0x11270000` (longitud `0x2300`) y la PHY en `0x11fa0000`. El host declara SPI 104, ocho relojes (`ufs`, `ufs_tick`, `ufs_axi`, `unipro_tick`, `unipro_mbist`, `aes_top`, `aes_infra`, `aes_bclk`), tres resets y suministros `vcc`/`vccq2`. El transporte de laboratorio presupone un controlador en exclusiva y una región DMA coherente. El modelo PCI de la VM proporciona esa región. Para el MT6779 faltan la secuencia de potencia y enlace del fabricante, las restricciones DMA y la retirada segura del controlador. [Referencia OPPO de UFS](https://github.com/oppo-source/android_kernel_oppo_mt6779/tree/0e1e01b9fb281b02d1f50f12ea475d881f3fafd5/drivers/scsi/ufs)
* **USB.** El FDT declara MTU3 en `0x11201000`, IPPC en `0x11203e00` y el host xHCI hijo en `0x11200000`. Las interrupciones de MTU3 y xHCI son SPI 96 y 97. El nodo declara `dr_mode=otg`, `usb-role-switch` y `maximum-speed=high-speed`. La rama del cargador MT6360 contiene un regulador llamado `usb-otg-vbus`. Esta declaración orienta el seguimiento de la alimentación, pero hace falta comprobar qué consumidor lo activa y medir la salida en rol host. `high-speed` es el límite declarado por este árbol. La velocidad efectiva requiere medir el enlace. [Referencia OPPO del controlador MTU3](https://github.com/oppo-source/android_kernel_oppo_mt6779/tree/0e1e01b9fb281b02d1f50f12ea475d881f3fafd5/drivers/usb/mtu3)

## Pruebas reproducibles en PC

* **QEMU ARM64.** Máquina `virt` de 6 GiB, ocho Cortex-A76 virtuales, GICv3, PSCI por SMC y firmware AAVMF. Se verificaron siete ciclos independientes CPU_ON64/respuesta/CPU_OFF, MPIDR, contador, intercambio de datos y dos asignaciones simultáneas, una por debajo y otra por encima de 4 GiB. En ambas se comprobó la cobertura del HOB de memoria del sistema, la ausencia de asignaciones HOB en conflicto, el tipo de RAM y la capacidad de caché WB en GCD, el tipo en el mapa UEFI y la traducción de escritura con caché WB en la MMU. Un patrón distinto por página permitió verificar ambas antes de liberarlas y comprobar su regreso a memoria convencional. Estos resultados pertenecen al modelo. [Máquina virt](https://www.qemu.org/docs/master/system/arm/virt.html)
* **UFS virtual.** El transporte propio enumeró dos LU ordinarias con REPORT LUNS y leyó sus capacidades y datos con READ CAPACITY(16) y READ(16). El dispositivo de bloques y Disk I/O rechazaron escrituras. Las imágenes de disco se conectaron en modo de solo lectura. Los controladores de partición y FAT de EDK2 abrieron GPT/FAT y el firmware ejecutó una segunda aplicación EFI desde la LU. El modelo de registros de host cubre errores de direccionamiento, respuesta y timeout bajo ASan/UBSan. Se ejecutó también el analizador estático de GCC.
* **USB virtual.** El teclado detrás del hub introdujo un comando en la Shell. Se recibió movimiento de un ratón conectado directamente y se ejecutó una aplicación EFI desde almacenamiento GPT/FAT detrás del hub. AAVMF suministró el host xHCI y la pila USB en esta prueba. Los resultados no miden VBUS ni validan el cableado del OPPO.

Desde la raíz del repositorio, se pueden ejecutar estas pruebas con EDK2, QEMU con modelo UFS, AAVMF, LLVM, mtools, dosfstools, util-linux y device-tree-compiler.

```sh
bash scripts/test_ufs_read.sh
bash scripts/test_qemu_hardware.sh
QEMU_RAM_GAP_RELOCATE=1 bash scripts/test_qemu_hardware.sh
python scripts/inspect_lk_memory.py /ruta/privada/runtime.dtb /ruta/privada/iomem.txt --dynamic-coverage --replay-linux --ssmr-log /ruta/privada/registro-kernel.txt
```

Para contrastar también la reserva del SCP, añadir `--scp-log /ruta/privada/registro-scp` a la orden del comparador. Acepta registros de texto o binarios y devuelve solo el intervalo corroborado para ese controlador.

Los ensayos de microSD física y el arranque histórico de WinPE permanecen documentados. Se conserva el perfil de cuatro bits a 13 MHz durante la consolidación. [microSD y WinPE](MICROSD.md) · [Orden de trabajo](ROADMAP.md)

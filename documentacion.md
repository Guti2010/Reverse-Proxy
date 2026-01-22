# Proyecto I

---

Instituto Tecnológico de Costa Rica\
Campus Tecnológico Central Cartago\
Escuela de Ingeniería en Computación\
Redes (IC 7602)\
Verano 2025-2026

Estudiantes:

- Miguel Cubero | 2023271617
- Alejandro Gutiérrez | 2023066266
- Deyton Hernández | 2023036696
- Pamela Morataya | 2022108818
- Anthony XXX | XXXX

\newpage

## 1. Introducción
En el contexto de las arquitecturas modernas orientadas a servicios, el uso de intermediarios de comunicación se ha convertido en un componente fundamental para garantizar seguridad, control y escalabilidad. Entre estos intermediarios, los reverse proxies desempeñan un papel clave al centralizar el acceso a múltiples servicios backend, abstraer su ubicación real y aplicar políticas comunes de autenticación, ruteo y optimización del tráfico.

El presente proyecto consiste en el diseño, implementación y despliegue de un reverse proxy desarrollado en lenguaje C, capaz de enrutar solicitudes HTTP hacia distintos servicios internos en función de reglas configurables. A diferencia de soluciones comerciales o frameworks existentes, la implementación se realiza desde bajo nivel, permitiendo comprender de forma detallada el funcionamiento del protocolo HTTP, el manejo de sockets y la aplicación de políticas de control sobre el tráfico entrante.

Adicionalmente, el sistema incorpora mecanismos de seguridad mediante autenticación por API Key, así como un sistema de caché configurable, respaldado por Redis, que permite reducir la latencia y la carga sobre los servicios backend. Dicho sistema de caché soporta múltiples algoritmos de reemplazo, seleccionables en tiempo de configuración, lo que permite analizar distintos comportamientos de desempeño.

El proyecto se despliega utilizando tecnologías de contenerización y orquestación modernas, específicamente Docker y Kubernetes, y se apoya en Helm Charts para la gestión parametrizada de la configuración. Esta aproximación facilita la portabilidad del sistema, su escalamiento horizontal y la separación clara entre lógica de aplicación y configuración de despliegue.

Finalmente, el desarrollo integra servicios backend de prueba que exponen endpoints HTTP estándar, permitiendo validar de manera práctica el correcto funcionamiento del ruteo, la autenticación, el caché y la comunicación entre componentes dentro de un entorno distribuido.

\newpage

## 2. Alcance y Objetivos del proyecto
### Alcance del Proyecto

El alcance del presente proyecto se centra en el desarrollo de un reverse proxy HTTP funcional, implementado en lenguaje C, capaz de operar como punto único de entrada hacia múltiples servicios backend desplegados en un entorno contenerizado y orquestado. El sistema se limita al manejo de tráfico HTTP sobre TCP y no contempla, dentro de este alcance, soporte para HTTPS, balanceo avanzado de carga ni terminación TLS.

El proxy implementado incluye las siguientes capacidades dentro de su alcance funcional:
- Recepción de solicitudes HTTP entrantes desde clientes externos.
- Ruteo dinámico de solicitudes hacia servicios internos en función del valor del encabezado Host.
- Aplicación de políticas de autenticación mediante API Keys.
- Implementación de un sistema de caché para respuestas HTTP, con soporte para múltiples algoritmos de reemplazo configurables.
- Integración con Redis como backend de caché compartido.
- Despliegue del sistema utilizando Docker y Kubernetes.
- Parametrización del despliegue mediante Helm Charts.

Quedan explícitamente fuera del alcance del proyecto aspectos como la persistencia de datos de aplicación, la implementación de lógica de negocio propia en los servicios backend, la gestión de certificados digitales o la observabilidad avanzada mediante métricas y trazas distribuidas.

### Objetivo General

Diseñar, implementar y desplegar un reverse proxy HTTP en lenguaje C que permita enrutar solicitudes hacia múltiples servicios backend, aplicando políticas de seguridad y caché configurables, dentro de un entorno contenerizado y orquestado con Kubernetes.

### Objetivos Específicos

- Implementar un servidor HTTP básico en lenguaje C utilizando sockets TCP.
- Desarrollar un mecanismo de ruteo basado en el encabezado Host de las solicitudes HTTP.
- Incorporar un sistema de autenticación mediante API Keys configurable por variables de entorno.
- Diseñar e integrar un sistema de caché HTTP con soporte para los algoritmos LRU, LFU, FIFO, MRU y selección aleatoria.
- Integrar Redis como almacenamiento externo de caché para permitir coherencia entre múltiples réplicas del proxy.
- Contenerizar la aplicación utilizando Docker, optimizando el tamaño de la imagen resultante.
- Desplegar el sistema completo en Kubernetes utilizando Deployments y Services.
- Gestionar la configuración del sistema mediante Helm Charts, separando la lógica de despliegue de los valores configurables.
- Validar el correcto funcionamiento del sistema mediante pruebas HTTP utilizando herramientas de línea de comandos.

\newpage

## 3. Arquitectura

La arquitectura del sistema se basa en un modelo de intermediación centralizada, donde un reverse proxy actúa como punto único de entrada para todas las solicitudes HTTP provenientes de clientes externos. Este enfoque permite desacoplar a los clientes de la topología interna de los servicios backend y aplicar políticas comunes de control, seguridad y optimización del tráfico.

El sistema está compuesto por los siguientes elementos principales:

- Cliente: Representa cualquier consumidor externo del sistema, como un navegador web o una herramienta de línea de comandos (por ejemplo, curl). El cliente no interactúa directamente con los servicios backend, sino únicamente con el reverse proxy.

- **Reverse Proxy** : Componente central del sistema. Recibe todas las solicitudes HTTP entrantes, valida las credenciales de acceso, consulta el sistema de caché cuando corresponde y enruta las solicitudes hacia el servicio backend adecuado según reglas configurables.

- **Servicios backend (upstreams)**:

    - Servicio web: Un servidor HTTP que representa un sitio web estático o dinámico.

    - Servicio API: Un servicio HTTP que expone endpoints de tipo GET y POST, utilizado para validar el ruteo y el reenvío de solicitudes con distintos métodos HTTP.

- **Redis**: Almacenamiento externo utilizado como backend del sistema de caché. Permite compartir el estado del caché entre múltiples instancias del reverse proxy, garantizando coherencia en escenarios de escalamiento horizontal.

La comunicación entre estos componentes sigue un flujo bien definido. El cliente envía una solicitud HTTP al reverse proxy, el cual analiza el encabezado Host para determinar el destino de la solicitud. Antes de reenviar la petición al servicio backend correspondiente, el proxy puede aplicar controles de autenticación y verificar si existe una respuesta válida almacenada en el caché. En caso de un acierto de caché (cache hit), la respuesta se devuelve directamente al cliente; de lo contrario (cache miss), la solicitud es reenviada al servicio backend, y la respuesta obtenida puede ser almacenada en Redis según la política de caché configurada.

Este diseño favorece la modularidad del sistema, ya que los servicios backend permanecen aislados del acceso externo y pueden ser modificados o escalados sin afectar a los clientes. Asimismo, el uso de Redis como componente independiente permite que el caché no dependa del estado local de una única instancia del proxy, lo cual resulta fundamental en entornos distribuidos.

![Arquitectura general del sistema](figuras/arquitectura_general.png)
*Figura 1. Arquitectura general del sistema.*

\newpage

## 4. Reverse Proxy
El reverse proxy constituye el núcleo funcional del sistema y es responsable de gestionar todas las solicitudes HTTP entrantes. Su implementación en lenguaje C permite un control explícito sobre el manejo de conexiones, el procesamiento de encabezados HTTP y la aplicación de políticas de decisión antes de reenviar las solicitudes a los servicios backend.

Desde el punto de vista funcional, el reverse proxy cumple las siguientes responsabilidades principales:

### Recepción y validación de Solicitudes HTTP
El proxy actúa como servidor HTTP, escuchando en un puerto configurable para aceptar conexiones entrantes. Al recibir una conexión, se encarga de leer la solicitud HTTP completa, respetando los límites configurados para el tamaño de encabezados y cuerpo del mensaje. Esta validación inicial previene solicitudes malformadas o excesivamente grandes que podrían comprometer la estabilidad del sistema.

Asimismo, el proxy identifica solicitudes especiales, como el endpoint de salud (/_health), las cuales son atendidas localmente sin ser reenviadas a ningún servicio backend. Este mecanismo permite verificar el estado del proxy de forma independiente al estado de los servicios internos.

### Autenticación mediante API Key
Antes de procesar cualquier solicitud destinada a un servicio backend, el proxy aplica una política de autenticación basada en API Keys. Esta política verifica la presencia y validez de una clave enviada en el encabezado HTTP correspondiente. En caso de que la autenticación falle, la solicitud es rechazada inmediatamente con el código de estado apropiado, evitando así tráfico innecesario hacia los servicios internos.

La activación o desactivación de este mecanismo, así como el conjunto de claves válidas, se controla mediante variables de entorno, lo que permite modificar la política de seguridad sin recompilar la aplicación.

### Sistemas de Caché de respuesta HTTP
Con el fin de optimizar el desempeño y reducir la carga sobre los servicios backend, el reverse proxy incorpora un sistema de caché de respuestas HTTP. Para cada solicitud elegible, el proxy genera una clave de caché basada en atributos de la solicitud, como el encabezado Host y la ruta solicitada.

Cuando una solicitud es recibida, el proxy consulta primero el sistema de caché. Si existe una respuesta válida almacenada (cache hit), esta se devuelve directamente al cliente. En caso contrario (cache miss), la solicitud se reenvía al servicio backend correspondiente y la respuesta obtenida puede ser almacenada en el caché, respetando los límites y políticas configuradas.

El sistema de caché soporta múltiples algoritmos de reemplazo, entre ellos Least Recently Used (LRU), Least Frequently Used (LFU), First-In First-Out (FIFO), Most Recently Used (MRU) y selección aleatoria. El algoritmo activo se selecciona en tiempo de ejecución mediante configuración externa.

### Ruteo de Solicitudes hacia Servicios Backend
El ruteo de solicitudes se realiza en función del valor del encabezado Host presente en la solicitud HTTP. El proxy mantiene un conjunto de reglas configurables que asocian valores de Host con direcciones de servicios backend internos. Si ninguna regla coincide, se utiliza un upstream por defecto previamente definido.

Este enfoque permite exponer múltiples servicios bajo un mismo punto de entrada, sin necesidad de que el cliente conozca la ubicación o el puerto real de cada servicio.

### Reenvío de solicitudes y retorno de respuestas
Una vez determinada la política aplicable a una solicitud (autenticación, caché y ruteo), el proxy establece una conexión con el servicio backend seleccionado y reenvía la solicitud HTTP. La respuesta del servicio backend es leída por el proxy y posteriormente devuelta al cliente original, manteniendo la semántica del protocolo HTTP.

Durante este proceso, el proxy registra información relevante sobre cada solicitud, incluyendo el cliente de origen, la decisión tomada, el servicio destino y la latencia asociada, lo cual facilita la observación del comportamiento del sistema durante las pruebas.

\newpage

## 5. Sistema de Caché
En escenarios donde múltiples clientes solicitan repetidamente los mismos recursos, reenviar cada solicitud al servicio backend resulta ineficiente. El uso de un caché intermedio permite responder directamente desde el proxy cuando la información solicitada no ha cambiado y aún es válida, lo cual se traduce en una mejora significativa en el rendimiento general del sistema.

Además, en un entorno orquestado como Kubernetes, el reverse proxy puede ejecutarse en múltiples réplicas. En este contexto, un caché local por instancia no garantiza coherencia entre réplicas, por lo que se requiere un almacenamiento de caché compartido.
El sistema de caché implementado soporta múltiples algoritmos de reemplazo, seleccionables en tiempo de configuración, lo que permite evaluar distintos criterios de retención y descarte de elementos en el caché. Los algoritmos soportados son:

- Least Recently Used (LRU): descarta el elemento que no ha sido utilizado recientemente.
- Least Frequently Used (LFU): descarta el elemento con menor frecuencia de acceso.
- First-In, First-Out (FIFO): descarta el elemento que fue almacenado primero.
- Most Recently Used (MRU): descarta el elemento utilizado más recientemente.
- Random: descarta un elemento seleccionado de forma aleatoria.

La selección del algoritmo activo se realiza mediante variables de entorno, lo que permite modificar el comportamiento del caché sin necesidad de recompilar la aplicación ni alterar el código fuente.

### Flujo de operación del Caché
Cuando el proxy recibe una solicitud HTTP elegible para caché, se sigue el siguiente flujo:

1. Se genera una clave de caché a partir de los atributos de la solicitud.
2. Se consulta Redis para verificar la existencia de una respuesta asociada.
3. En caso de cache hit, la respuesta almacenada se devuelve directamente al cliente.
4. En caso de cache miss, la solicitud se reenvía al servicio backend correspondiente.
5. La respuesta obtenida del backend se almacena en Redis, respetando el TTL y la política de reemplazo configurada.
6. La respuesta es finalmente enviada al cliente.

Este flujo garantiza un comportamiento consistente del caché independientemente de la instancia del proxy que atienda la solicitud.

![Flujo Reddis](figuras/detalle_proxy.png)
*Figura 2: Flujo de operación del sistema de caché con Redis*

\newpage

## 6. Contenerización con Docker
Para facilitar la portabilidad, el despliegue y la ejecución del reverse proxy en distintos entornos, la aplicación se empaqueta utilizando Docker. La contenerización permite encapsular el binario del proxy junto con sus dependencias, garantizando un comportamiento consistente independientemente del sistema operativo subyacente o del entorno de ejecución.

La construcción de la imagen del proxy se realiza mediante un Dockerfile de múltiples etapas (multi-stage build). En una primera etapa se utiliza una imagen base con las herramientas necesarias para compilar el código fuente en lenguaje C. En esta etapa se generan los artefactos binarios del proxy. Posteriormente, en una segunda etapa, se emplea una imagen base mínima que únicamente contiene el binario resultante y las librerías estrictamente necesarias para su ejecución.

Este enfoque presenta varias ventajas. En primer lugar, reduce significativamente el tamaño de la imagen final, lo que disminuye los tiempos de descarga y arranque de los contenedores. En segundo lugar, separa claramente el entorno de compilación del entorno de ejecución, minimizando la superficie de ataque y mejorando la seguridad del sistema desplegado.

La configuración del reverse proxy dentro del contenedor se realiza exclusivamente mediante variables de entorno, las cuales son inyectadas en tiempo de ejecución por el orquestador. Este diseño evita la inclusión de configuraciones estáticas dentro de la imagen y permite reutilizar el mismo contenedor en distintos escenarios, modificando únicamente los valores de configuración según sea necesario.

Gracias a la contenerización, el reverse proxy puede ejecutarse tanto de forma aislada como dentro de un clúster de Kubernetes, manteniendo el mismo comportamiento funcional. Esta característica resulta fundamental para el posterior despliegue orquestado y para la escalabilidad horizontal del sistema.

\newpage

## 7. Despliegue en Kubernetes
El sistema se despliega sobre Kubernetes como plataforma de orquestación de contenedores, lo que permite administrar la ejecución del reverse proxy y de los servicios backend de manera declarativa, escalable y tolerante a fallos. Kubernetes se encarga de mantener el estado deseado de cada componente, reiniciando automáticamente los contenedores en caso de fallos y facilitando la comunicación interna entre servicios.

Cada componente del sistema se ejecuta dentro de un Deployment, el cual define la imagen de contenedor correspondiente y el número de réplicas deseadas. El reverse proxy se despliega con múltiples réplicas, permitiendo demostrar escalabilidad horizontal y continuidad del servicio ante la falla de una instancia. Los servicios backend, correspondientes al servicio web y al servicio API, se despliegan como componentes independientes dentro del mismo clúster. Redis se instala mediante un Helm Chart dedicado, garantizando una configuración reproducible y alineada con los requerimientos del proyecto.

La exposición y comunicación entre componentes se realiza a través de Kubernetes Services, los cuales proporcionan direcciones estables y mecanismos de descubrimiento basados en DNS. El reverse proxy se expone hacia la máquina host mediante un Service de tipo NodePort, permitiendo el acceso externo al sistema a través de un puerto fijo. Por su parte, los servicios backend y Redis se exponen únicamente mediante Services de tipo ClusterIP, asegurando que estos componentes no sean accesibles directamente desde el exterior del clúster y que todo el tráfico externo pase obligatoriamente por el proxy.

La comunicación interna entre el reverse proxy y los servicios backend se basa en el uso de los nombres de los Services como identificadores DNS. Este enfoque desacopla al proxy de las direcciones IP de los pods, permitiendo que los servicios backend puedan ser escalados o reemplazados sin afectar la conectividad del sistema. De forma similar, todas las réplicas del proxy se conectan al mismo servicio Redis, garantizando coherencia en el sistema de caché compartido.

Adicionalmente, el reverse proxy expone un endpoint de salud (/_health) que es utilizado por Kubernetes para supervisar el estado de los contenedores. Este endpoint se integra con los mecanismos de readiness y liveness probes, permitiendo que Kubernetes determine cuándo una instancia está lista para recibir tráfico y cuándo debe ser reiniciada. Este mecanismo contribuye a la estabilidad y disponibilidad general del sistema.

![Despliegue en Kubernetes](figuras/arquitectura_kubernetes.png)
*Figura 3: Arquitectura del sistema desplegado en Kubernetes*

\newpage

## 8. Implementación mediante Helm Charts
Con el fin de facilitar el despliegue, la reutilización y la parametrización del sistema en Kubernetes, se emplean Helm Charts como mecanismo de gestión de configuración. Helm permite definir plantillas reutilizables para los recursos de Kubernetes y separar de manera clara la lógica de despliegue de los valores específicos de configuración.

El proyecto define un Helm Chart que encapsula todos los recursos necesarios para la ejecución del sistema, incluyendo los Deployments y Services del reverse proxy, así como los Deployments y Services correspondientes a los servicios backend. Esta estructura permite desplegar el sistema completo mediante un único comando, garantizando consistencia entre entornos y reduciendo la posibilidad de errores manuales.

La configuración dinámica del reverse proxy se realiza principalmente a través del archivo values.yaml, el cual centraliza los parámetros configurables del sistema. Entre estos parámetros se incluyen el puerto de escucha del proxy, las reglas de ruteo basadas en el encabezado Host, el upstream por defecto, los límites de tamaño de las solicitudes, las políticas de autenticación y los parámetros asociados al sistema de caché. Dichos valores son inyectados en los contenedores mediante ConfigMaps y Secrets, permitiendo modificar el comportamiento del sistema sin necesidad de reconstruir las imágenes de contenedor.

El uso de Secrets para el almacenamiento de información sensible, como las API Keys, asegura que estos datos no se encuentren embebidos en el código fuente ni en los manifiestos de despliegue, reforzando la seguridad del sistema. Por su parte, los ConfigMaps permiten administrar configuraciones no sensibles de forma estructurada y versionable.

Gracias a Helm, el sistema puede ser instalado, actualizado o eliminado de manera controlada utilizando comandos estándar, lo que simplifica tanto el ciclo de desarrollo como el proceso de demostración del proyecto. Asimismo, la parametrización proporcionada por Helm facilita la adaptación del despliegue a distintos escenarios, como cambios en el número de réplicas del proxy o en las políticas de caché utilizadas.

\newpage

## 9. Pruebas y Resultados

Esta sección describe la batería de pruebas automatizadas utilizada para validar el funcionamiento del reverse proxy y sus políticas asociadas. Las pruebas se ejecutan mediante un script en PowerShell y están diseñadas para ser repetibles, determinísticas y ejecutables en un entorno Kubernetes local o equivalente.

Alcance de las pruebas

Las pruebas cubren las funcionalidades principales solicitadas en el proyecto, específicamente:

- Disponibilidad del servicio y verificación del estado de salud del proxy.
- Enrutamiento correcto por nombre de host (Host header).
- Control de acceso a la aplicación web mediante autenticación basada en formulario.
- Manejo de sesiones mediante cookies.
- Protección del API mediante API Key.
- Comportamiento esperado ante credenciales inválidas o ausencia de credenciales.

Es importante destacar que esta batería de pruebas está diseñada para la configuración estándar definida en los archivos de valores (values.yaml) y plantillas Helm del proyecto. Las pruebas asumen las siguientes condiciones por defecto:

- Namespace Kubernetes: rp
- Release de Helm: proyecto
- Servicio expuesto: release-proxy
- Acceso local mediante kubectl port-forward
- Credenciales web válidas conocidas para pruebas
- API Key configurada de forma estática
- Políticas de autenticación y autorización homogéneas para todos los servicios

Cualquier modificación a estas condiciones debe reflejarse explícitamente en el script de pruebas o en los parámetros de ejecución, ya que de lo contrario los resultados podrían no ser válidos.
Las pruebas se ejecutan de forma secuencial y se agrupan lógicamente:

- **PR-01**: Validación del endpoint de salud (/_health), confirmando código HTTP 200 y contenido esperado.
- **PR-02**: Acceso a la aplicación web sin autenticación, verificando redirección al formulario de login.
- **PR-03**: Acceso directo a la página de login web.
- **PR-04**: Intento de autenticación web con credenciales inválidas y verificación del rechazo.
- **PR-05**: Autenticación web con credenciales válidas y creación de sesión.
- **PR-06**: Acceso a la aplicación web utilizando una sesión válida.
- **PR-07**: Acceso al API sin API Key, validando rechazo por falta de autenticación.
- **PR-08**: Acceso al API con API Key válida, validando autorización correcta.

Cada prueba valida tanto el código HTTP como, cuando aplica, aspectos relevantes del contenido de la respuesta. Si todas las pruebas se completan correctamente, el script finaliza indicando explícitamente que el conjunto de pruebas fue exitoso. En caso de fallo, la ejecución se detiene inmediatamente, proporcionando información detallada del error para facilitar el diagnóstico.

Al finalizar, el script asegura la limpieza del entorno cerrando el proceso de port-forward, evitando procesos huérfanos o puertos abiertos innecesarios.

\newpage

## 10. Guía de Instalación

Esta sección describe el procedimiento de instalación y despliegue del proyecto en un clúster Kubernetes mediante Helm. Adicionalmente, se dispone de una guía breve de referencia en video en YouTube: [Guía de Instalación](https://youtu.be/oFOd2Q6B-sA?si=2vNVITfnfq_a_7ZQ)

### Prerrequisitos

Para ejecutar el proyecto correctamente, el equipo debe contar con los siguientes componentes instalados y operativos:

- Docker Desktop o Docker Engine, con el servicio de Docker en ejecución.
- Acceso a un clúster Kubernetes funcional (por ejemplo, Kubernetes habilitado en Docker Desktop, Minikube o kind).
- `kubectl` instalado y configurado para comunicarse con el clúster objetivo.
- Helm versión 3.
- PowerShell (Windows), según el flujo de comandos documentado en este repositorio.

De forma opcional, se pueden verificar las versiones y conectividad mediante los siguientes comandos:

```powershell
docker version
kubectl version --client
kubectl cluster-info
helm version
```

### Procedimiento de instalación y despliegue

El despliegue se realiza desde la raíz del repositorio, donde se ubican las carpetas proxy y proyecto(chart de Helm). El proceso se compone de dos pasos principales:

Primero, se construye la imagen Docker del reverse proxy:

```powershell
docker build -t c-reverse-proxy:dev -f .\proxy\Dockerfile .\proxy
```

Posteriormente, se despliega el proyecto en Kubernetes utilizando Helm. Este comando crea el namespace `rp` en caso de no existir y aplica la configuración definida en el archivo values del chart:

```powershell
helm upgrade --install proyecto .\proyecto -n rp --create-namespace -f .\proyecto\values.yaml
```

### Consideraciones sobre el tipo de clúster

En entornos donde el clúster Kubernetes no comparte directamente el repositorio local de imágenes (por ejemplo, kind o Minikube), es posible que el contenedor no encuentre la imagen recién construida y el Pod quede en estado ImagePullBackOff. En estos casos, se debe cargar la imagen en el clúster antes de ejecutar el despliegue con Helm.

Para kind:

```powershell
kind load docker-image c-reverse-proxy:dev
```

Para Minikube:

```powershell
minikube image load c-reverse-proxy:dev
```

### Verificación posterior al despliegue

Una vez completada la instalación, se recomienda verificar el estado del release y los recursos desplegados en el namespace rp:

```powershell
kubectl get pods -n rp
kubectl get svc  -n rp
helm status proyecto -n rp
```

La instalación se considera exitosa cuando los Pods se encuentran en estado Running y el release de Helm reporta estado deployed.


\newpage

## 11. Observaciones

1. El proyecto implementa de forma correcta un reverse proxy como punto único de entrada, centralizando el enrutamiento, la autenticación y la autorización de los servicios expuestos.
2. El uso de Kubernetes y Helm proporciona una base sólida para el despliegue reproducible, facilitando la parametrización de la solución mediante archivos de valores.
3. La separación lógica entre tráfico web y tráfico API, basada en el encabezado Host, está claramente definida y se valida mediante pruebas automatizadas.
4. Las políticas de seguridad implementadas cubren escenarios básicos pero fundamentales, como autenticación web por formulario y protección del API mediante API Key.
5. El endpoint de salud permite verificar de manera simple y efectiva la disponibilidad del servicio, lo cual es clave para operaciones y monitoreo.
6. La batería de pruebas automatizadas demuestra un enfoque orientado a calidad, validando los flujos críticos del sistema de forma repetible.
7. El uso de kubectl port-forward para pruebas locales simplifica el proceso de validación sin requerir exposición externa del servicio.
8. La configuración estándar está claramente asumida en las pruebas, lo que facilita su ejecución en entornos controlados o académicos.
9. La estructura del repositorio refleja una organización lógica entre código del proxy, chart de Helm, pruebas y documentación.
10. El proyecto cumple con los requerimientos funcionales planteados, demostrando una integración coherente entre infraestructura, seguridad y validación.

\newpage

## 12. Recomendaciones

1. Incorporar manejo de secretos mediante Kubernetes Secrets o un gestor externo, evitando credenciales y API Keys estáticas en archivos de configuración o scripts.
2. Extender las pruebas automatizadas para cubrir configuraciones no estándar, como políticas de autenticación diferenciadas por servicio o roles de usuario.
3. Implementar métricas y logging estructurado para facilitar el monitoreo y la detección temprana de fallos en ambientes productivos.
4. Considerar la incorporación de TLS y certificados válidos para asegurar el tráfico tanto web como API en escenarios reales.
5. Añadir pruebas de carga y estrés que permitan evaluar el comportamiento del proxy bajo condiciones de alta concurrencia.
6. Documentar explícitamente los supuestos de seguridad y las limitaciones actuales del sistema para evitar malentendidos en futuras extensiones del proyecto.
7. Automatizar la ejecución de las pruebas dentro de un pipeline de CI/CD, asegurando validación continua ante cambios de código o configuración.
8. Evaluar la posibilidad de desacoplar la lógica de autenticación para facilitar futuras integraciones con mecanismos externos como OAuth o LDAP.
9. Incluir validaciones más estrictas sobre los encabezados HTTP y el manejo de errores para reducir superficies de ataque.
10. Mantener la documentación técnica actualizada conforme se agreguen nuevas políticas, servicios o escenarios de despliegue.
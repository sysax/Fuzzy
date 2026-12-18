# Especificación Técnica: Arquitectura Multitenant Serverless con Turso y Qt/QML

Este documento detalla la arquitectura descentralizada y serverless (sin backend propio) para la aplicación médica **FuzzyCloud**. Toda la lógica de enrutamiento y el aislamiento de datos por clínica se delegan de forma directa en la infraestructura global de **Turso** mediante consultas desde el cliente móvil/escritorio desarrollado en **Qt/QML (C++)**.

---

## 🏛️ 1. Arquitectura de Infraestructura en Turso

La arquitectura elimina la necesidad de un servidor propio mediante una estrategia de doble nivel de bases de datos utilizando tokens con privilegios segregados:

### A. Base de Datos Central (`doctorcloud-control`)
Es el enrutador central del sistema. Almacena las identidades globales y las credenciales de acceso a cada tenant.
*   **Seguridad:** La aplicación Qt/QML lleva incrustado de forma fija un **Token de Solo Lectura** (`--read-only`) generado desde la CLI de Turso. Cualquier intento de inyección SQL o alteración desde el cliente será rechazado por la infraestructura de Turso.

### B. Bases de Datos de los Tenants (`clinica-sanjose`, `clinica-santamaria`, etc.)
Archivos SQLite independientes y aislados físicamente por cada cliente/clínica.
*   **Seguridad:** Los tokens de acceso completo (Lectura/Escritura) de estas bases de datos están encriptados/almacenados únicamente dentro de la base de datos de control y solo se descargan a la memoria RAM del dispositivo tras una autenticación exitosa.

---

## 🗄️ 2. Modelo de Datos Central (Esquema de Control)

Esta estructura debe crearse en la base de datos `doctorcloud-control`:

```sql
-- 1. Tabla de Usuarios Únicos Globales
CREATE TABLE usuarios (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    email TEXT UNIQUE NOT NULL,
    password_hash TEXT NOT NULL, -- SHA-256 generado en el cliente Qt
    nombre TEXT NOT NULL
);

-- 2. Tabla de Clínicas / Tenants
CREATE TABLE clinicas (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    nombre TEXT NOT NULL,
    turso_url TEXT NOT NULL,      -- Ej: libsql://clinica-sanjose-org.turso.io
    token_acceso TEXT NOT NULL    -- Token de escritura/lectura exclusivo para esta DB
);

-- 3. Tabla Intermedia de Accesos y Roles (Relación Muchos a Muchos)
CREATE TABLE accesos_clinicas (
    usuario_id INTEGER,
    clinica_id INTEGER,
    rol TEXT NOT NULL,            -- 'veterinario' o 'cliente'
    PRIMARY KEY (usuario_id, clinica_id),
    FOREIGN KEY (usuario_id) REFERENCES usuarios(id),
    FOREIGN KEY (clinica_id) REFERENCES clinicas(id)
);
```

---

## 🔄 3. Casos de Uso y Flujos de Ejecución

### Caso de Uso 1: El Veterinario Multiclínica
**Escenario:** El Dr. Carlos trabaja por turnos en la *Clínica San José* y en la *Clínica Santa María*. Necesita alternar entre entornos sin mezclar historiales médicos ni pacientes.

#### Flujo Lógico:
1.  **Inicio de Sesión Local:** El veterinario ingresa su correo y contraseña en la interfaz QML.
2.  **Haseo Criptográfico:** El componente de Qt (C++) transforma la contraseña en un hash SHA-256 utilizando `QCryptographicHash`.
3.  **Consulta de Enrutamiento:** Utilizando el token fijo de solo lectura, la app lanza la siguiente consulta directa a `doctorcloud-control`:
    ```sql
    SELECT c.nombre, c.turso_url, c.token_acceso, a.rol
    FROM usuarios u
    JOIN accesos_clinicas a ON u.id = a.usuario_id
    JOIN clinicas c ON a.clinica_id = c.id
    WHERE u.email = ? AND u.password_hash = ?;
    ```
4.  **Despliegue del Selector (QML):** Al recibir las filas correspondientes a ambas clínicas, la app muestra un menú dinámico: *"¿En qué clínica deseas trabajar hoy?"*.
5.  **Intercambio en Caliente (Hot-Swapping):** Al seleccionar *Clínica San José*, el `TursoClient` de C++ guarda temporalmente en memoria RAM la URL y el Token de esa sede.
6.  **Aislamiento de Operaciones:** A partir de este momento, todas las consultas de pacientes o agendas médicas se ejecutan directamente contra el archivo aislado de San José. Al cerrar sesión, la memoria se limpia por completo.

---

### Caso de Uso 2: El Cliente (Dueño de Mascotas)
**Escenario:** Laura es dueña del perro "Max" (atendido en *Clínica San José*) y del gato "Félix" (atendido en *Clínica Santa María* por una especialidad). Desea ver el estado de sus mascotas de forma unificada.

#### Flujo Lógico:
1.  **Autenticación y Carga de Contexto:** Laura inicia sesión. La app móvil descarga de la DB de control las dos clínicas a las que está asociada como rol `'cliente'`.
2.  **Vista de Historial Consolidado (Hot-Swapping Transparente):**
    *   Cuando Laura presiona la pestaña de **"Max (Perro)"**, la aplicación móvil configura dinámicamente las credenciales de la *Clínica San José* y ejecuta:
        ```sql
        SELECT id, nombre, historial_medico FROM pacientes WHERE dueño_usuario_id = ?;
        ```
    *   Si Laura cambia inmediatamente a la pestaña de **"Félix (Gato)"**, el motor de Qt desconecta silenciosamente el puntero de red, carga la URL y el Token de la *Clínica Santa María* y repite la consulta en esa base de datos independiente.
3.  **Seguridad en el Lado del Cliente:** Dado que Laura solo posee tokens específicos para sus clínicas correspondientes, no existe riesgo técnico ni de permisos de que pueda consultar bases de datos ajenas, garantizando un entorno multi-tenant robusto y de alto rendimiento.


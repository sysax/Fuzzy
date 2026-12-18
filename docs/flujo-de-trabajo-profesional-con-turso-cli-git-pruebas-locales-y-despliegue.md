# Flujo de trabajo profesional con Turso CLI, Git, pruebas locales y despliegue

**Guía práctica para Linux Mint/Ubuntu**
**Stack de referencia:** Turso CLI, libSQL/SQLite, Atlas (migraciones versionadas), Git y GitHub Actions.
**Clientes:** Qt Quick/QML (`fuzzy_desktop` como máster de clínica, `fuzzy_mobile` offline-first) sobre la librería `fuzzy_core`.
**Objetivo:** trabajar con cambios reproducibles, probarlos localmente y desplegarlos de forma controlada a staging y producción en una arquitectura offline-first (PC de clínica como autoridad local, Turso como verdad global y sincronización remota).

> **Protocolo vinculante.** Este documento sustituye a `docs/flujo_trabajo_supabase_cli_git_ci_cd.md`. El espíritu es idéntico — Git guarda el código y las migraciones; la CLI reproduce y aplica el esquema; las pruebas verifican el comportamiento; CI/CD automatiza las comprobaciones y el despliegue. Solo cambia la herramienta y se añaden las prácticas que impone el offline-first.

## 1. Resumen del flujo

```mermaid
flowchart TD
    A["Issue / tarea"] --> B["Rama feature/*"]
    B --> C["Cambios de esquema como migraciones Atlas versionadas"]
    C --> D["Pruebas locales: rebuild SQLite + seed + tests SQLite/QtTest"]
    D --> E["Commit y push a GitHub"]
    E --> F["Pull Request a develop"]
    F --> G["CI: validación automática"]
    G --> H["Merge a develop → despliegue a STAGING Turso"]
    H --> I["Validación funcional / aceptación"]
    I --> J["Release aprobado a main"]
    J --> K["Despliegue a PRODUCCIÓN Turso + runbook de másters de clínica"]
    K --> L["Verificación, monitorización y plan de reversión"]
```

**Principio clave:** Git guarda el código y las migraciones; Atlas reproduce y aplica el esquema SQLite/libSQL; las pruebas verifican el comportamiento; CI/CD automatiza las comprobaciones; el máster de clínica y Turso reciben los cambios de forma controlada.

## 2. Arquitectura de entornos

| Entorno | Propósito | Datos | Quién lo modifica |
|---|---|---|---|
| Local | Desarrollo diario | Ficticios | Desarrollador |
| Staging | Validación previa a producción | Sintéticos o anonimizados | CI/CD y equipo autorizado |
| Producción | Usuarios reales | Reales | Pipeline autorizado y administradores |

Recomendación: **dos bases Turso separadas**, `fuzzyapp-staging` y `fuzzyapp-production`. El entorno local no es una base remota: es el SQLite embebido de `fuzzy_core` (o `turso dev` si necesitas probar extensiones o features libSQL sobre HTTP).

**Diferencia clave con la arquitectura anterior:** la producción es *distribuida*. No hay un único destino: además de la base `fuzzyapp-production` en Turso, cada clínica corre un **máster local** (la app `fuzzy_desktop` con su SQLite). El despliegue a producción siempre tiene dos partes: esquema en Turso (automatizable por CI) y actualización de los másters (runbook de la sección 16).

Nunca uses datos personales reales en pruebas locales ni en staging. No ejecutes pruebas destructivas contra producción.

## 3. Requisitos

En Linux Mint/Ubuntu:

- Git.
- Turso CLI.
- Atlas (gestor de migraciones; admite esquemas SQL y HCL sobre SQLite/libSQL).
- `sqlite3` (CLI local para inspección y dumps).
- Cuenta de Turso con las bases remotas separadas para staging y producción.
- Repositorio GitHub si se usará GitHub Actions.

Comprueba las herramientas:

```bash
git --version
turso --version
atlas version
sqlite3 --version
```

Fija y revisa las versiones de Turso CLI y Atlas en el proyecto para que el equipo y CI usen versiones compatibles. Documentación oficial de instalación:
https://docs.turso.tech/local-development y https://atlasgo.io/guides/sqlite/turso

## 4. Estructura recomendada del repositorio

```text
FuzzyApp/
├── fuzzy_core/                  # Dominio, DAOs, servicios, sync (UI-agnóstico)
├── fuzzy_desktop/               # Qt Quick/QML (app clínica + servidor de sync LAN)
├── fuzzy_mobile/                # Qt Quick/QML (app cliente offline-first)
├── db/
│   ├── migrations/              # Migraciones Atlas versionadas (dialecto SQLite)
│   ├── seed.sql                 # Datos ficticios para desarrollo
│   └── atlas.hcl                # Configuración de entornos de Atlas
├── docs/                        # Plan, runbooks, mockups
├── tests/                       # Pruebas de aplicación y de esquema
├── .github/workflows/
│   ├── ci.yml                   # Validación en PR
│   └── deploy.yml               # Despliegue staging / producción
├── .gitignore
└── README.md
```

Versiona `db/migrations/`, `db/seed.sql` (no sensible), `db/atlas.hcl` y los workflows. No versiones contraseñas, tokens de Turso, bases `.db` locales ni dumps con datos reales. Añade `*.db`, `*.db-journal`, `*.dump` al `.gitignore`.

## 5. Inicializar un proyecto nuevo

Autentica la CLI y crea la carpeta de migraciones:

```bash
turso auth login
atlas migrate new init --dir "file://db/migrations"
```

Para desarrollo diario no necesitas ningún servidor: `fuzzy_core` trabaja contra un archivo SQLite embebido (creado por las migraciones). Si necesitas probar features libSQL específicas sobre HTTP, levanta un servidor local:

```bash
turso dev
```

Registra la configuración inicial:

```bash
git add db/migrations db/atlas.hcl .gitignore
git commit -m "chore: inicializar migraciones Atlas + Turso local"
```

(Si el repositorio ya existe, no ejecutes `git init` de nuevo sin comprobar su estado.)

## 6. Crear y aplicar una migración

Crea una migración con nombre descriptivo:

```bash
atlas migrate new create_customers --dir "file://db/migrations"
```

Atlas crea un archivo SQL con prefijo de versión. Edítalo. Ejemplo con las convenciones del proyecto (PK bigint, `uuid` para sync, timestamps en milisegundos UTC):

```sql
create table clientes (
    id integer primary key,
    uuid text not null unique,
    nombre text not null,
    correo text not null unique,
    clinica_id integer not null,
    created_at integer not null,
    updated_at integer not null,
    deleted_at integer,
    sync_state text not null default 'local'
);
```

Aplica todas las migraciones a una base local limpia y ejecuta el seed:

```bash
rm -f local.db
atlas migrate apply --dir "file://db/migrations" --url "sqlite://local.db?mode=rwc"
sqlite3 local.db ".read db/seed.sql"
```

Comprueba el estado:

```bash
atlas migrate status --dir "file://db/migrations" --url "sqlite://local.db"
git diff
git status
```

### Migraciones: reglas de equipo

1. No edites una migración que ya se haya aplicado a un entorno compartido o producción; crea otra migración correctiva.
2. Cada migración debe ser pequeña, descriptiva y revisable.
3. Prueba las migraciones desde una base limpia (borrar el archivo y re-aplicar) — con SQLite es cuestión de segundos.
4. Revisa cuidadosamente operaciones destructivas (`DROP TABLE`, `DROP COLUMN`) y cambios de tipos: con SQLite algunas requieren tabla nueva + copia.
5. Para cambios incompatibles, usa estrategia por etapas: añadir, migrar datos, cambiar la aplicación y retirar lo antiguo en una versión posterior.
6. No guardes datos reales de usuarios en `seed.sql`.
7. **Sin RLS:** SQLite no tiene políticas de fila. Toda regla de acceso (rol × clínica × tabla) se implementa en los servicios de `fuzzy_core` y en el servidor de sync, y se prueba como test de servicio. Una regla sin test no existe.

## 7. Flujo diario con Git

Crea una rama por tarea:

```bash
git switch -c feature/customers
```

Realiza cambios en el SQL y en el código. Prueba localmente:

```bash
rm -f local.db
atlas migrate apply --dir "file://db/migrations" --url "sqlite://local.db?mode=rwc"
sqlite3 local.db ".read db/seed.sql"
# Ejecutar suites de esquema y de aplicación
git diff --check
git status
```

Guarda y abre PR hacia `develop`:

```bash
git add db/ fuzzy_core/ fuzzy_desktop/ fuzzy_mobile/ tests/
git commit -m "feat: agregar esquema de clientes"
git push -u origin feature/customers
```

En el PR deben revisarse:

- Migraciones SQL, orden de ejecución y dialecto SQLite.
- Autorización en servicios (la antigua RLS): matriz rol × clínica × tabla y sus pruebas.
- **Compatibilidad del protocolo de sync** (sección 14): ¿un móvil con la versión anterior seguirá sincronizando?
- Pruebas y datos de seed.
- Posibles pérdidas o transformaciones de datos.
- Cambios de configuración y secretos.

Evita commits con tokens de Turso, contraseñas o dumps con datos reales.

## 8. Pruebas locales

### 8.1 Prueba de reproducibilidad

Borrar el SQLite local, re-aplicar migraciones, ejecutar seed y arrancar la app. El objetivo es verificar que el esquema se reconstruye desde archivos versionados, no desde cambios manuales de tu máquina.

### 8.2 Pruebas de base de datos

Prueba al menos:

- Restricciones `NOT NULL`, `UNIQUE`, `CHECK` y claves foráneas (`PRAGMA foreign_keys = ON`).
- Casos válidos e inválidos.
- Transacciones y consistencia (bloqueos de cupo, unicidad de cargo).
- Triggers, vistas y *read models* locales.
- Reglas de autorización de los servicios (reemplazo directo de las antiguas suites de RLS): mismo rol, misma clínica, mismo aislamiento entre dueños.
- Migraciones desde estado inicial limpio.

La suite de esquema corre contra SQLite en proceso — sin Docker, sin contenedores, segundos.

### 8.3 Pruebas de aplicación

Para los clientes Qt/C++/QML:

- Pruebas unitarias de servicios y repositorios (`QtTest`).
- Pruebas del servidor de sync LAN contra un HTTP falso: respuestas, errores, timeouts y pérdida de conexión.
- **Modo offline obligatorio:** outbox de eventos, duplicados (idempotencia por UUID), conflictos LWW, seed interrumpido, red caída a mitad de lote.
- Verifica que ningún binario contiene tokens de Turso ni secretos.
- Usa únicamente usuarios y datos ficticios.

### 8.4 Comprobación antes de integrar

Como mínimo, el PR debe pasar: `git diff --check`, rebuild limpio desde cero, suite de esquema, suite de aplicación. No integres una migración que no pueda aplicarse desde cero.

## 9. Vincular los proyectos remotos

Autentica y crea las bases separadas por entorno:

```bash
turso auth login
turso db create fuzzyapp-staging
turso db show fuzzyapp-staging --url
turso db tokens create fuzzyapp-staging
```

Exporta URL y token como variables de entorno (`TURSO_DATABASE_URL_STAGING`, `TURSO_DATABASE_TOKEN_STAGING`) y aplica migraciones con Atlas sobre `libsql://`:

```bash
export TURSO_DATABASE_URL_STAGING=$(turso db show fuzzyapp-staging --url)
atlas migrate status \
  --dir "file://db/migrations" \
  --url "libsql://${TURSO_DATABASE_URL_STAGING#libsql://}?authToken=${TURSO_DATABASE_TOKEN_STAGING}"
```

Reglas:

- Confirma siempre a qué base apuntas antes de aplicar cambios; no confíes solo en el nombre de la carpeta.
- Un token de base por entorno, con el alcance mínimo y caducidad definida; jamás el token de producción en la máquina de desarrollo.
- El token de base **no** es autenticación de usuario: la app móvil nunca lo embebe. El login de usuarios es el del máster/servicio de auth.

## 10. Despliegue manual controlado a staging

Después de integrar el PR en `develop`:

1. Confirma que las pruebas locales y la CI pasaron.
2. Verifica la base de staging y sus variables.
3. Revisa las migraciones pendientes con `atlas migrate status`.
4. Ejecuta una simulación con `--dry-run`.
5. Aplica las migraciones.
6. Ejecuta el seed solo si la base es nueva; después, el seed nunca se re-aplica en remoto.
7. Ejecuta pruebas de aceptación (incluido un smoke test de sync con un móvil contra el máster de staging).

Comandos de referencia:

```bash
atlas migrate status  --dir "file://db/migrations" --url "<libsql://staging>"
atlas migrate apply   --dir "file://db/migrations" --url "<libsql://staging>" --dry-run
atlas migrate apply   --dir "file://db/migrations" --url "<libsql://staging>"
```

## 11. Despliegue profesional con CI/CD

```text
Pull Request
  ├── Validar formato y cambios
  ├── Aplicar migraciones a SQLite efímero desde cero
  ├── Ejecutar pruebas de esquema (SQLite)
  ├── Ejecutar pruebas de aplicación (QtTest + sync)
  └── Bloquear el merge si algo falla

Merge a develop
  └── Aplicar migraciones a STAGING (Turso)
      └── Pruebas de aceptación

Release aprobado / main
  └── Aprobación protegida
      └── Aplicar migraciones a PRODUCCIÓN (Turso)
          └── Runbook de másters de clínica (manual)
```

### Secretos de CI

Configura los secretos desde GitHub, no en el repositorio:

- `TURSO_API_TOKEN`: token de la API de Turso para la CLI, alcance mínimo (solo CI).
- `TURSO_DATABASE_TOKEN_STAGING` / `TURSO_DATABASE_TOKEN_PRODUCTION`: un token de base por entorno.
- `TURSO_DB_STAGING` / `TURSO_DB_PRODUCTION` y `TURSO_ORG`: variables de entorno, no secretos.

Usa secretos separados por entorno, permisos mínimos y entornos protegidos de GitHub con aprobación manual para producción. No imprimas secretos en logs.

### Ejemplo conceptual de workflow

El siguiente YAML es una **plantilla orientativa**, no un pipeline completo. Fija versiones de acciones y CLIs, y añade las pruebas propias.

```yaml
name: CI

on:
  pull_request:
    branches: [develop, main]

jobs:
  database-check:
    runs-on: ubuntu-latest
    steps:
      - name: Checkout
        uses: actions/checkout@v4

      - name: Install Turso CLI
        run: curl -sSfL https://get.tur.so/install.sh | bash

      - name: Install Atlas
        run: curl -sSf https://atlasgo.sh | sh

      - name: Validate migrations
        run: atlas migrate validate --dir "file://db/migrations"

      - name: Rebuild database from migrations
        run: |
          atlas migrate apply --dir "file://db/migrations" --url "sqlite://ci.db?mode=rwc"
          sqlite3 ci.db ".read db/seed.sql"

      # Ejecutar aquí las pruebas de esquema.

  qt-build:
    runs-on: ubuntu-latest
    steps:
      - uses: actions/checkout@v4
      # Instalar Qt, configurar CMake, ejecutar qmllint y ctest
      # (incluye suites de sync, outbox y LWW).
```

Un workflow separado de despliegue se ejecuta solo tras aprobar la rama o release, usa el token y la base del entorno correcto, y aplica con `atlas migrate apply --dry-run` → `atlas migrate apply`. **La actualización de los másters de clínica no es automatizable por CI:** sigue el runbook de la sección 16 y regístrala por sede.

## 12. Estrategia de ramas recomendada

| Rama | Propósito | Destino |
|---|---|---|
| `feature/*` | Desarrollo de una tarea | PR hacia `develop` |
| `develop` | Integración de cambios | Staging |
| `main` | Código aprobado para release | Producción (Turso + másters) |

Para equipo individual o muy pequeño, ramas de tarea y PRs ligeros. Lo importante: staging y producción son destinos distintos y las migraciones pasan por revisión.

## 13. Despliegue seguro de cambios de esquema

Una migración puede fallar aunque haya pasado pruebas, por diferencias de datos, bloqueos o volumen. Antes de producción:

- Verifica el respaldo y que sabes restaurarlo:

```bash
turso db shell fuzzyapp-production .dump > backup-prod-$(date +%F).sql
```

- El `.dump` permite reconstruir la base y no contiene tablas internas. Guárdalo también del SQLite de cada máster antes de actualizarlo.
- Evalúa tiempo de ejecución de migraciones grandes y cambios de tipo en SQLite (rebuild de tabla).
- Despliega primero cambios aditivos; elimina elementos antiguos en otra versión cuando sea seguro.
- Comprueba estado y logs tras desplegar (`atlas migrate status`).
- Ten un procedimiento de reversión documentado. Con migraciones que ya modificaron datos suele ser más seguro una migración correctiva que deshacer.

**Una migración aplicada no es un respaldo.** El historial de Atlas no sustituye los dumps ni la estrategia de recuperación.

## 14. Compatibilidad del protocolo de sincronización

Regla exclusiva del offline-first: el contrato entre móvil, máster y Turso es parte del esquema.

1. Todo mensaje/lote de sync lleva `proto_version`; el máster tolera clientes hasta N versiones atrás.
2. Cambios al protocolo son aditivos primero (campos opcionales); retiro de campos en una versión posterior.
3. Un cambio de protocolo requiere prueba de "cliente viejo contra máster nuevo" en CI.
4. El formato del seed (paquete DB + zip de imágenes) se versiona junto a `proto_version`.
5. Si no puedes garantizar compatibilidad, exige actualización del cliente antes de aplicar el cambio en el máster y documéntalo como puerta de release.

## 15. El sembrado como artefacto de release

El paquete de instalación inicial (SQLite comprimido + zip de imágenes) no es un archivo cualquiera: es un artefacto de release.

- CI lo regenera en cada release, con checksum y `proto_version`.
- Cada release debe probar: seed desde cero, seed interrumpido (kill a mitad → reintentar sin estado híbrido) y seed sobre una instalación vieja (re-sembrado).
- El seed de desarrollo (`db/seed.sql`) nunca viaja a producción; el paquete real se genera desde los datos del máster.

## 16. Runbook del máster de clínica

La producción distribuida exige un procedimiento por sede. Antes de actualizar un máster:

1. **Respaldo:** `.dump` del SQLite del máster local a un archivo externo.
2. **Instalación:** desplegar el release aprobado (`fuzzy_desktop`).
3. **Esquema:** el máster aplica las migraciones pendientes al arrancar (o según runbook del release).
4. **Smoke test en sitio:** login del personal, una lectura, un evento de móvil por LAN, verificación de push a Turso.
5. **Registro:** anotar versión, fecha y responsable por sede.

Reversión de un máster: reinstalar la versión anterior, restaurar el `.dump`, y re-aplicar el replay de `sync_change_log` que no llegó a subir a Turso. Practica este procedimiento en staging antes de necesitarlo en producción.

## 17. Checklist de lanzamiento

### Antes del PR

- [ ] La tarea tiene rama propia.
- [ ] Las migraciones están versionadas (Atlas).
- [ ] No hay secretos ni tokens en Git.
- [ ] El rebuild desde cero funciona (migraciones + seed).
- [ ] Las pruebas de esquema y aplicación pasan.
- [ ] Las reglas de autorización de servicios están probadas.
- [ ] Compatibilidad de sync con clientes previos verificada o documentada.

### Antes de staging

- [ ] CI aprobada.
- [ ] Base de staging identificada correctamente.
- [ ] `atlas migrate apply --dry-run` revisado.
- [ ] Migraciones aplicadas.
- [ ] Smoke test de sync móvil ↔ máster en staging.
- [ ] Pruebas de aceptación completadas.

### Antes de producción

- [ ] Revisión y aprobación del release.
- [ ] `.dump` de producción y de cada máster verificados.
- [ ] Base y token de producción confirmados.
- [ ] Compatibilidad de protocolo revisada.
- [ ] Despliegue ejecutado por CI/CD autorizada.
- [ ] Runbook de másters ejecutado y registrado por sede.
- [ ] Verificación posterior, monitorización y plan de fallos conocidos.

## 18. Errores que debes evitar

- Modificar producción manualmente sin registrar el cambio en migraciones.
- Compartir tokens de Turso o incluirlos en Git o en el binario del móvil.
- Aplicar migraciones sin revisar el destino y el SQL pendiente (`--dry-run`).
- Embeber el token de base en el móvil como si fuera autenticación de usuario.
- Suponer que una regla de acceso está cubierta porque "el cliente no la consulta": sin RLS, la autorización sin test no existe.
- Publicar un cambio de protocolo de sync que rompe clientes viejos.
- Re-aplicar el seed en una base remota con datos.
- Desplegar cambios incompatibles con másters que todavía usan la versión anterior.
- Confundir el historial de migraciones con un respaldo.
- Actualizar un máster de clínica sin `.dump` previo ni smoke test.

## 19. Documentación oficial

1. [Turso — Local Development](https://docs.turso.tech/local-development)
2. [Turso — Referencia de la CLI (`db shell`, tokens, `.dump`)](https://docs.turso.tech/cli/db/shell)
3. [Atlas — Guía de SQLite + Turso](https://atlasgo.io/guides/sqlite/turso)
4. [Atlas — Migraciones versionadas y `migrate apply`](https://atlasgo.io/versioned/apply)
5. [libSQL — Ejecución de SQL sobre HTTP (pipeline)](https://github.com/tursodatabase/libsql/blob/main/docs/HTTP_V2_SPEC.md)
6. [Turso — Embedded Replicas (sync local ↔ cloud)](https://docs.turso.tech/features/embedded-replicas/introduction)

---

## Recomendación final

Empieza con un flujo reproducible en local: migraciones Atlas versionadas, rebuild de SQLite desde cero, seed ficticio, pruebas de esquema y de sync, commits pequeños. Después añade staging (base Turso separada) y, cuando el proceso sea estable, automatiza CI/CD con aprobación explícita antes de producción. La actualización de los másters de clínica siempre es un runbook documentado, nunca un paso automático.

Para FuzzyApp, conserva las responsabilidades separadas: Qt construye los clientes y el máster; Atlas + Turso CLI gestionan el esquema, el entorno local y los despliegues de las bases; el protocolo de sync es parte del contrato de release y se prueba como tal.
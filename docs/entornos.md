# Entornos

FuzzyCloud opera tres niveles de entorno: **local**, **staging** y **producción**. El plan de desarrollo
([`PLAN.md`](PLAN.md)) fija el diseño; este documento registra cómo se configuran y se ejecutan.

## Local

- Bases SQLite: `db/local/{clinic,portal,inbox,directory}.db` (fuera de Git).
- Migraciones: Atlas con los entornos locales de `db/atlas.hcl` (`clinic`, `portal`, `inbox`, `directory`).
- Reconstrucción desde cero: `tools/db-rebuild.sh`.
- Validación: `atlas migrate validate --dir "file://db/migrations/<schema>"`.
- Check completo (esquema + build + pruebas + QML): `tools/check.sh`.

## Staging (Turso)

- Bases: un grupo Turso por clínica — `fuzzy-clinic-<slug>` y `fuzzy-inbox-<slug>` —
  más un `fuzzy-directory` global (público) y los portales que nazcan en las pruebas.
  El grupo de staging tiene dos clínicas provisionadas (`staging-1` y `staging-2`).
- Migraciones remotas: la URL real de cada base se resuelve con la CLI
  (`tools/turso-url.sh`, que normaliza `turso://`/`https://` a `libsql://`)
  y el token de grupo viaja en `TURSO_DATABASE_TOKEN_STAGING` (cada base tiene
  su propio hostname; `libsql://<nombre>` no existe):

  ```bash
  export TURSO_API_TOKEN=<token de plataforma con scope mínimo>
  export TURSO_DATABASE_TOKEN_STAGING=<token de grupo de la clínica>

  CLINIC_URL="$(tools/turso-url.sh fuzzy-clinic-staging-1)"
  INBOX_URL="$(tools/turso-url.sh fuzzy-inbox-staging-1)"

  atlas migrate apply --config file://db/atlas.hcl --env staging-clinic \
    --url "${CLINIC_URL}?authToken=${TURSO_DATABASE_TOKEN_STAGING}"
  atlas migrate apply --config file://db/atlas.hcl --env staging-inbox \
    --url "${INBOX_URL}?authToken=${TURSO_DATABASE_TOKEN_STAGING}"
  ```

  El directorio se publica con `tools/publish-directory.sh` (previa
  `--dry-run`) o con el workflow `publish-directory.yml` al tocar
  `directory/clinicas.json`.

- Provisionamiento de las dos clínicas de staging:

  ```bash
  tools/provision-clinic.sh
  ```

- Directorio público: `directory/clinicas.json` se publica en la base
  `fuzzy-directory` (variable `TURSO_DIRECTORY_DB`, con `TURSO_DB_STAGING`
  como alias; default `fuzzy-directory`). El workflow
  [`.github/workflows/publish-directory.yml`](../.github/workflows/publish-directory.yml)
  lo hace al integrar en `main` y a mano con `workflow_dispatch`.

## Producción

- Una cuenta de Turso por clínica (D18): grupo `fuzzy-clinic-<slug>`, base de dominio
  `fuzzy-clinic-<slug>` y base de buzón `fuzzy-inbox-<slug>`. Los portales son bases
  `fuzzy-portal-<uuid>`, una por dueño.
- Alta de una sede: `tools/provision-production.sh` (con `--dry-run` primero y
  `--confirmar-produccion` después). Crea el grupo, las bases, el token de grupo y aplica las
  migraciones de clínica y buzón resolviendo la URL real de cada base con
  `tools/turso-url.sh`. El token queda en `secrets/` con permisos `0600` y se mueve al
  keyring del nodo.
- Despliegue de esquema: workflow manual `deploy.yml`, con el entorno `production`
  (rama `main`, wait timer de 15 min, secreto `TURSO_DATABASE_TOKEN` propio y
  autoaprobación documentada en [`produccion.md`](produccion.md) §2.1). Resuelve la
  URL real con `TURSO_API_TOKEN` (o el input `url`). Por defecto ejecuta una
  simulación; solo escribe con `aplicar=true`.
- Nodo: el escritorio aplica las migraciones embebidas al arrancar; `fuzzy-admin migrar` cubre el
  caso de un nodo detenido o una base nueva.
- Respaldos: `tools/backup.sh --db` para el máster y `tools/backup.sh --turso` para Turso, con
  retención y verificación. Restauración: `fuzzy-admin restaurar --confirmar` (deja copia previa) y
  simulacro con `tools/rollback-drill.sh`.
- Operación: [`produccion.md`](produccion.md), [`runbook-master.md`](runbook-master.md),
  [`runbook-portal.md`](runbook-portal.md) y [`registro-clinicas.md`](registro-clinicas.md).

## Variables de entorno

| Variable | Uso |
|---|---|
| `TURSO_API_TOKEN` | Token de API de Turso para la CLI y `tools/turso-url.sh` (scope mínimo, solo CI/entorno protegido) |
| `TURSO_DATABASE_TOKEN_STAGING` | Token de base de staging (`--url "${URL}?authToken=..."`) |
| `TURSO_DATABASE_TOKEN` | Token de base del entorno protegido en GitHub (`staging`/`production`) |
| `TURSO_DIRECTORY_DB` | Nombre de la base del directorio (`fuzzy-directory` por defecto) |
| `TURSO_DB_STAGING` | Alias de `TURSO_DIRECTORY_DB` (compatibilidad) |
| `TURSO_ORG` | Organización de Turso |
| `TURSO` | Ruta a la CLI de Turso (default `tools/../.tools/bin/turso` vía script) |
| `ATLAS` | Ruta a la CLI de Atlas |
| `FUZZY_ADMIN` | Ruta a `fuzzy-admin` (default `build/fuzzy_admin/fuzzy-admin`) |
| `FUZZY_BACKUP_DIR` | Destino de respaldos (default `backups/`, ignorado por Git) |
| `QT_PREFIX` | Instalación de Qt 6.11.2 para build/QML |

Los secretos (tokens de base, API) se configuran por entorno, nunca en Git. Ver
[`flujo-de-trabajo-profesional-con-turso-cli-git-pruebas-locales-y-despliegue.md`](flujo-de-trabajo-profesional-con-turso-cli-git-pruebas-locales-y-despliegue.md) §11.

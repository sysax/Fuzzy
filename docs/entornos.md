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

- Grupo dedicado `fuzzy-staging` en `aws-sa-east-1`, separado de cualquier
  grupo con datos reales (el grupo `clinicas` y su base `data` quedan fuera
  del alcance de staging y de CI). Bases actuales:
  `fuzzy-clinic-staging-1`, `fuzzy-inbox-staging-1` y `fuzzy-directory`.
  Los tokens de CI solo abren ese grupo o la base del directorio, nunca el
  grupo `clinicas`.
- Migraciones remotas: la URL real de cada base se resuelve con la CLI
  (`tools/turso-url.sh`, que normaliza `turso://`/`https://` a `libsql://`)
  y el token de grupo viaja en `TURSO_DATABASE_TOKEN_STAGING` (cada base tiene
  su propio hostname; `libsql://<nombre>` no existe):

  ```bash
  export TURSO_API_TOKEN=<token de organización solo en la terminal del operador>
  export TURSO_DATABASE_TOKEN_STAGING=<token de grupo de staging>

  CLINIC_URL="$(tools/turso-url.sh fuzzy-clinic-staging-1)"
  INBOX_URL="$(tools/turso-url.sh fuzzy-inbox-staging-1)"

  atlas migrate apply --dir "file://$PWD/db/migrations/clinic" \
    --url "${CLINIC_URL}?authToken=${TURSO_DATABASE_TOKEN_STAGING}"
  atlas migrate apply --dir "file://$PWD/db/migrations/inbox" \
    --url "${INBOX_URL}?authToken=${TURSO_DATABASE_TOKEN_STAGING}"
  ```

- Provisionamiento: por defecto
  `tools/provision-clinic.sh` crea cada clínica de staging en su propio grupo
  `fuzzy-clinic-<slug>` (D18). Para el grupo compartido de staging:

  ```bash
  tools/provision-clinic.sh --group fuzzy-staging --slug staging-1 --directorio
  ```

  Admite `--slug` y `--dry-run`. Los tokens quedan en
  `secrets/clinic-<slug>.token` con permisos `0600`.

- Directorio público: `directory/clinicas.json` se publica en la base
  `fuzzy-directory` del grupo `fuzzy-staging`. El workflow
  [`.github/workflows/publish-directory.yml`](../.github/workflows/publish-directory.yml)
  lo hace al integrar en `main` cambios en `directory/clinicas.json` y a mano
  con `workflow_dispatch`. Usa la variable de entorno `TURSO_DIRECTORY_URL`
  (URL real resuelta) y el secreto `TURSO_DIRECTORY_TOKEN` (token de base
  limitado a `fuzzy-directory`, no un token de grupo). No necesita
  `TURSO_API_TOKEN`, la CLI de Turso ni un token que alcance las bases de
  clínicas: `tools/publish-directory.sh` envía todas las sentencias en una
  única petición HTTPS al endpoint Hrana v2 (`BEGIN`/`DELETE`/`INSERT`/`COMMIT`
  en una transacción atómica). Mientras solo haya sedes sintéticas apunta al
  entorno `staging`; al publicar la primera sede real se cambia a `production`.

- Configuración GitHub del entorno `staging` al 2026-12-18:
  secreto `TURSO_DATABASE_TOKEN` (token de grupo `fuzzy-staging`), secreto
  `TURSO_DIRECTORY_TOKEN` (token de base de `fuzzy-directory`), variable
  `TURSO_DIRECTORY_URL` y sin `TURSO_API_TOKEN`. Para desplegar esquema de
  staging se pasa `url` con la URL resuelta por el operador:

  ```bash
  gh workflow run deploy.yml \
    -f entorno=staging -f componente=clinic -f base=fuzzy-clinic-staging-1 \
    -f url="$(tools/turso-url.sh fuzzy-clinic-staging-1)" -f aplicar=false
  ```

## Producción

- Una cuenta de Turso por clínica (D18): grupo `fuzzy-clinic-<slug>`, base de dominio
  `fuzzy-clinic-<slug>` y base de buzón `fuzzy-inbox-<slug>`. Los portales son bases
  `fuzzy-portal-<uuid>`, una por dueño.
- Alta de una sede: `tools/provision-production.sh` (con `--dry-run` primero y
  `--confirmar-produccion` después). Crea el grupo, las bases, el token de grupo y aplica las
  migraciones de clínica y buzón resolviendo la URL real de cada base con
  `tools/turso-url.sh`. El token queda en `secrets/` como archivo temporal `0600`; el
  operador lo introduce en Ajustes → Sincronización (llavero del sistema) y lo borra con
  `tools/provision-production.sh --slug <slug> --borrar-token`.
- Despliegue de esquema: workflow manual `deploy.yml`, con el entorno `production`
  (rama `main`, wait timer de 15 min, secreto `TURSO_DATABASE_TOKEN` propio,
  `TURSO_DIRECTORY_TOKEN` y variable `TURSO_DIRECTORY_URL` para el directorio,
  y autoaprobación documentada en [`produccion.md`](produccion.md) §2.1).
  Resuelve la URL real con `TURSO_API_TOKEN` (o el input `url`). Por defecto
  ejecuta una simulación; solo escribe con `aplicar=true`.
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
| `TURSO_API_TOKEN` | Token de organización para la CLI y `tools/turso-url.sh`; solo en la terminal del operador o en `production` si no se pasa `url` |
| `TURSO_DATABASE_TOKEN_STAGING` | Token de grupo de staging (`--url "${URL}?authToken=..."`) |
| `TURSO_DATABASE_TOKEN` | Token de base/grupo del entorno protegido en GitHub (`staging`/`production`) |
| `TURSO_DIRECTORY_URL` | URL real `libsql://` de la base del directorio |
| `TURSO_DIRECTORY_TOKEN` | Token de base limitado a `fuzzy-directory` (secreto del entorno para publicar el directorio) |
| `TURSO_ORG` | Organización de Turso |
| `TURSO` | Ruta a la CLI de Turso (default `tools/../.tools/bin/turso` vía script) |
| `ATLAS` | Ruta a la CLI de Atlas |
| `FUZZY_ADMIN` | Ruta a `fuzzy-admin` (default `build/fuzzy_admin/fuzzy-admin`) |
| `FUZZY_BACKUP_DIR` | Destino de respaldos (default `backups/`, ignorado por Git) |
| `QT_PREFIX` | Instalación de Qt 6.11.2 para build/QML |

Los secretos (tokens de base, API) se configuran por entorno, nunca en Git. Ver
[`flujo-de-trabajo-profesional-con-turso-cli-git-pruebas-locales-y-despliegue.md`](flujo-de-trabajo-profesional-con-turso-cli-git-pruebas-locales-y-despliegue.md) §11.

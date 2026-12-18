#!/usr/bin/env bash
# Publica el directorio de clínicas (directory/clinicas.json) en Turso.
# Fase 0/2 del plan.
#
# El directorio es de solo lectura para la app (D22) y lo publica CI desde
# directory/clinicas.json. La publicación reemplaza el contenido de forma
# atómica: primero borra lo anterior y luego inserta el JSON actual, todo en
# una transacción. Así una clínica dada de baja no queda publicada.
#
# Uso:
#   tools/publish-directory.sh [--dry-run] [--archivo <json>]
#
# Entorno:
#   · TURSO_DIRECTORY_URL + TURSO_DATABASE_TOKEN: ruta recomendada para CI.
#     El token es de base, limitado a `fuzzy-directory` (nunca de grupo).
#   · TURSO_DIRECTORY_DB (default fuzzy-directory) + TURSO_API_TOKEN o sesión:
#     resuelve la base por nombre con la CLI.
#   · TURSO: ruta a la CLI (default .tools/bin/turso).
#
# `--dry-run` imprime el SQL escapado sin tocar Turso.

set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
TURSO="${TURSO:-$ROOT/.tools/bin/turso}"
TURSO_DB="${TURSO_DIRECTORY_DB:-${TURSO_DB_STAGING:-fuzzy-directory}}"
TURSO_URL="${TURSO_DIRECTORY_URL:-}"
TURSO_TOKEN="${TURSO_DATABASE_TOKEN:-}"
ARCHIVO="$ROOT/directory/clinicas.json"
DRY_RUN=0

uso() {
    sed -n '2,20p' "$0"
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --dry-run) DRY_RUN=1; shift ;;
        --archivo) ARCHIVO="${2:-}"; shift 2 ;;
        --help|-h) uso; exit 0 ;;
        *) printf 'Opción desconocida: %s\n' "$1" >&2; uso >&2; exit 1 ;;
    esac
done

if [[ ! -f "$ARCHIVO" ]]; then
    printf 'Falta el archivo del directorio: %s\n' "$ARCHIVO" >&2
    exit 1
fi
if [[ ! "$TURSO_DB" =~ ^[a-z0-9]([a-z0-9-]*[a-z0-9])?$ ]]; then
    printf 'Nombre de base inválido: %s\n' "$TURSO_DB" >&2
    exit 1
fi

SQL="$(python3 - "$ARCHIVO" <<'PY'
import json
import sys
import uuid

ruta = sys.argv[1]
try:
    with open(ruta, encoding="utf-8") as archivo:
        data = json.load(archivo)
except (OSError, json.JSONDecodeError) as error:
    print(f"Directorio inválido: {error}", file=sys.stderr)
    sys.exit(1)

clinicas = data.get("clinicas") if isinstance(data, dict) else data
if not isinstance(clinicas, list):
    print("El directorio debe tener una lista 'clinicas'.", file=sys.stderr)
    sys.exit(1)


def fallar(mensaje):
    print(f"Directorio inválido: {mensaje}", file=sys.stderr)
    sys.exit(1)


def texto(valor, campo, requerido=False):
    if valor is None:
        valor = ""
    if not isinstance(valor, str):
        fallar(f"'{campo}' debe ser texto.")
    if requerido and not valor.strip():
        fallar(f"'{campo}' es obligatorio.")
    if "\x00" in valor:
        fallar(f"'{campo}' no puede contener NUL.")
    return "'" + valor.replace("'", "''") + "'"


def entero(valor, campo):
    if isinstance(valor, bool) or not isinstance(valor, int) or valor < 0:
        fallar(f"'{campo}' debe ser un entero no negativo.")
    return str(valor)


def booleano(valor, campo):
    if not isinstance(valor, bool):
        fallar(f"'{campo}' debe ser booleano.")
    return "1" if valor else "0"


lineas = [
    "BEGIN;",
    "DELETE FROM clinicas_publicas;",
]

for indice, clinica in enumerate(clinicas):
    if not isinstance(clinica, dict):
        fallar(f"la clínica #{indice + 1} no es un objeto.")
    try:
        uuid.UUID(str(clinica.get("uuid", "")))
    except (ValueError, AttributeError):
        fallar(f"la clínica #{indice + 1} tiene un uuid inválido.")
    uuid_txt = str(uuid.UUID(str(clinica["uuid"])))

    nombre = texto(clinica.get("nombre"), "nombre", requerido=True)
    ciudad = texto(clinica.get("ciudad"), "ciudad")
    direccion = texto(clinica.get("direccion"), "direccion")
    telefono = texto(clinica.get("telefono"), "telefono")
    inbox_url = texto(clinica.get("inbox_url"), "inbox_url", requerido=True)
    inbox_token = texto(clinica.get("inbox_token"), "inbox_token", requerido=True)
    zona = texto(
        clinica.get("zona_horaria") or "America/Bogota", "zona_horaria", requerido=True
    )
    activa = booleano(clinica.get("activa", True), "activa")
    updated_at = entero(clinica.get("updated_at", 0), "updated_at")

    lineas.append(
        "INSERT INTO clinicas_publicas "
        "(uuid, nombre, ciudad, direccion, telefono, inbox_url, inbox_token, "
        "activa, updated_at, zona_horaria) VALUES "
        f"('{uuid_txt}', {nombre}, {ciudad}, {direccion}, {telefono}, "
        f"{inbox_url}, {inbox_token}, {activa}, {updated_at}, {zona});"
    )

lineas.append("COMMIT;")
print("\n".join(lineas))
PY
)"

if [[ "$DRY_RUN" -eq 1 ]]; then
    printf '%s\n' "$SQL"
    exit 0
fi

if [[ ! -x "$TURSO" ]]; then
    printf 'No existe Turso CLI en %s. Define TURSO.\n' "$TURSO" >&2
    exit 1
fi

if [[ -n "$TURSO_URL" ]]; then
    if [[ -z "$TURSO_TOKEN" ]]; then
        printf 'Falta TURSO_DATABASE_TOKEN para la URL del directorio.\n' >&2
        exit 1
    fi
    if [[ ! "$TURSO_TOKEN" =~ ^[A-Za-z0-9._~-]+$ ]]; then
        printf 'El token del directorio tiene caracteres inválidos.\n' >&2
        exit 1
    fi
    URL="$("$ROOT/tools/turso-url.sh" --validar "$TURSO_URL")"
    DESTINO="${URL}?authToken=${TURSO_TOKEN}"
else
    DESTINO="$TURSO_DB"
fi

"$TURSO" db shell "$DESTINO" "$SQL"

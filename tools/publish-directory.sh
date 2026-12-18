#!/usr/bin/env bash
# Publica el directorio de clínicas (directory/clinicas.json) en Turso.
# Fase 0/2 del plan.
#
# El directorio es de solo lectura para la app (D22) y lo publica CI desde
# directory/clinicas.json. La publicación reemplaza el contenido en una sola
# transacción (una petición al endpoint Hrana v2 de Turso): borra lo anterior
# e inserta el JSON actual; si algo falla, no deja la tabla a medias. Así una
# clínica dada de baja no queda publicada.
#
# Uso:
#   tools/publish-directory.sh [--dry-run] [--archivo <json>]
#
# Entorno:
#   · TURSO_DIRECTORY_URL: URL real `libsql://` de la base del directorio.
#   · TURSO_DATABASE_TOKEN: token de base limitado a `fuzzy-directory`
#     (nunca un token de grupo que alcance bases de clínicas).
#
# `--dry-run` imprime el SQL escapado sin tocar Turso.

set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
ARCHIVO="$ROOT/directory/clinicas.json"
DRY_RUN=0

uso() {
    sed -n '2,19p' "$0"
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

if [[ "$DRY_RUN" -eq 1 ]]; then
    exec python3 "$ROOT/tools/publish-directory.py" --archivo "$ARCHIVO" --dry-run
fi

if [[ -z "${TURSO_DIRECTORY_URL:-}" ]]; then
    printf 'Falta TURSO_DIRECTORY_URL para publicar el directorio.\n' >&2
    exit 1
fi
if [[ -z "${TURSO_DATABASE_TOKEN:-}" ]]; then
    printf 'Falta TURSO_DATABASE_TOKEN para publicar el directorio.\n' >&2
    exit 1
fi
if [[ ! "${TURSO_DATABASE_TOKEN}" =~ ^[A-Za-z0-9._~-]+$ ]]; then
    printf 'El token del directorio tiene caracteres inválidos.\n' >&2
    exit 1
fi

URL="$("$ROOT/tools/turso-url.sh" --validar "$TURSO_DIRECTORY_URL")"
export TURSO_DIRECTORY_URL="$URL"
exec python3 "$ROOT/tools/publish-directory.py" --archivo "$ARCHIVO"

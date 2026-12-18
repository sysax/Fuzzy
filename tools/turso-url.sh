#!/usr/bin/env bash
# Resuelve y valida la URL real de una base Turso y la entrega como
# `libsql://`, el esquema que acepta Atlas (la CLI puede devolver `turso://`).
#
# Turso no publica una base como `libsql://<nombre>`: cada una tiene un
# hostname propio (`libsql://<nombre>-<org>.turso.io`). Este helper centraliza
# la resolución con la CLI y la validación para los workflows y runbooks.
#
# Uso:
#   tools/turso-url.sh <base>
#   tools/turso-url.sh --validar <url>
#
# Requisitos:
#   · Turso CLI (TURSO, PATH o .tools/bin/turso)
#   · TURSO_API_TOKEN o sesión de `turso auth login` para resolver por nombre

set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

uso() {
    sed -n '2,15p' "$0"
}

resolver_turso() {
    if [[ -n "${TURSO:-}" ]]; then
        if [[ ! -x "$TURSO" ]]; then
            printf 'No existe Turso CLI en %s. Define TURSO.\n' "$TURSO" >&2
            exit 1
        fi
        printf '%s\n' "$TURSO"
    elif command -v turso >/dev/null 2>&1; then
        command -v turso
    elif [[ -x "$ROOT/.tools/bin/turso" ]]; then
        printf '%s\n' "$ROOT/.tools/bin/turso"
    else
        printf 'No se encontró Turso CLI. Ejecuta tools/install-tools.sh o define TURSO.\n' >&2
        exit 1
    fi
}

validar_url() {
    local url="$1"
    # Sin usuario, contraseña, puerto, query ni fragmento: el token viaja aparte.
    # `turso db show --url` devuelve `turso://` en bases nuevas y las URLs HTTP
    # de Turso son `https://`; Atlas solo entiende `libsql://`.
    if [[ ! "$url" =~ ^(libsql|turso|https)://[a-z0-9]([a-z0-9-]*[a-z0-9])?(\.[a-z0-9]([a-z0-9-]*[a-z0-9])?)+/?$ ]]; then
        printf 'URL de Turso inválida: %s\n' "$url" >&2
        printf 'Se esperaba una URL libsql://, turso:// o https:// de <host>.turso.io sin credenciales ni parámetros.\n' >&2
        exit 1
    fi
    local host="${url#*://}"
    host="${host%/}"
    if [[ ! "$host" =~ \.turso\.io$ ]]; then
        printf 'La URL no apunta a un host de Turso: %s\n' "$url" >&2
        exit 1
    fi
    printf 'libsql://%s\n' "$host"
}

if [[ $# -eq 1 && ( "$1" == "--help" || "$1" == "-h" ) ]]; then
    uso
    exit 0
fi

if [[ $# -eq 2 && "$1" == "--validar" ]]; then
    validar_url "$2"
    exit 0
fi

if [[ $# -ne 1 ]]; then
    uso >&2
    exit 1
fi

BASE="$1"
if [[ ! "$BASE" =~ ^[a-z0-9]([a-z0-9-]*[a-z0-9])?$ ]]; then
    printf 'Nombre de base inválido: %s\n' "$BASE" >&2
    exit 1
fi

TURSO_BIN="$(resolver_turso)"
if ! salida="$("$TURSO_BIN" db show "$BASE" --url 2>&1)"; then
    printf 'No se pudo resolver la URL de %s: %s\n' "$BASE" "$salida" >&2
    exit 1
fi

# La CLI puede acompañar la URL con avisos; la última línea no vacía es la URL.
URL="$(printf '%s\n' "$salida" | awk 'NF { linea = $0 } END { print linea }')"
validar_url "$URL"

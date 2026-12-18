#!/usr/bin/env bash
# Provisiona clínicas en Turso (staging) con un solo comando (Fase 0/2).
#
# Por cada clínica crea:
#   · grupo Turso `fuzzy-clinic-<slug>` (D18: un grupo por clínica), o usa el
#     grupo indicado con `--group`
#   · base `fuzzy-clinic-<slug>` (dominio de la sede)
#   · base `fuzzy-inbox-<slug>` (buzón de altas de primera visita)
#   · token de grupo para el nodo, escrito en `secrets/staging-<slug>.token`
#     con permisos 0600 (nunca se imprime)
#
# Uso:
#   tools/provision-clinic.sh [--group <grupo>] [--slug <slug>] [--directorio] [--dry-run]
#   tools/provision-clinic.sh            # dos clínicas de staging en grupos propios
#
# Requisitos:
#   · Turso CLI en .tools/bin (o en $TURSO)
#   · TURSO_API_TOKEN de organización para crear grupos, o de grupo para crear
#     bases dentro de un grupo existente.

set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
TURSO="${TURSO:-$ROOT/.tools/bin/turso}"
GRUPO=""
SLUGS=("staging-1" "staging-2")
CREAR_DIRECTORIO=0
DRY_RUN=0

uso() {
    sed -n '2,19p' "$0"
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --group) GRUPO="${2:-}"; shift 2 ;;
        --slug) SLUGS=("${2:-}"); shift 2 ;;
        --directorio) CREAR_DIRECTORIO=1; shift ;;
        --dry-run) DRY_RUN=1; shift ;;
        --help|-h) uso; exit 0 ;;
        *) printf 'Opción desconocida: %s\n' "$1" >&2; uso >&2; exit 1 ;;
    esac
done

if [[ -n "$GRUPO" && ! "$GRUPO" =~ ^[a-z0-9]([a-z0-9-]*[a-z0-9])?$ ]]; then
    printf 'Grupo inválido: %s\n' "$GRUPO" >&2
    exit 1
fi
for slug in "${SLUGS[@]}"; do
    if [[ ! "$slug" =~ ^[a-z0-9]([a-z0-9-]{0,30}[a-z0-9])?$ ]]; then
        printf 'Slug inválido: %s\n' "$slug" >&2
        exit 1
    fi
done
if [[ "$CREAR_DIRECTORIO" -eq 1 && -z "$GRUPO" ]]; then
    printf '--directorio exige --group para no crear un grupo suelto.\n' >&2
    exit 1
fi

asegurar_grupo() {
    local group="$1"
    if [[ "$DRY_RUN" -eq 1 ]]; then
        printf 'turso group create %s --wait\n' "$group"
        return
    fi
    if ! "$TURSO" group show "$group" >/dev/null 2>&1; then
        "$TURSO" group create "$group" --wait
    fi
}

provision_clinic() {
    local slug="$1"
    local group="${GRUPO:-fuzzy-clinic-${slug}}"
    local token_file="$ROOT/secrets/clinic-${slug}.token"

    printf 'Provisionando clínica staging: %s (grupo %s)\n' "$slug" "$group"
    asegurar_grupo "$group"

    if [[ "$DRY_RUN" -eq 1 ]]; then
        printf 'turso db create fuzzy-clinic-%s --group %s --wait\n' "$slug" "$group"
        printf 'turso db create fuzzy-inbox-%s --group %s --wait\n' "$slug" "$group"
        printf 'turso db tokens create fuzzy-clinic-%s --group > %s\n' "$slug" "$token_file"
        return
    fi

    "$TURSO" db create "fuzzy-clinic-${slug}" --group "$group" --wait
    "$TURSO" db create "fuzzy-inbox-${slug}" --group "$group" --wait

    umask 077
    mkdir -p "$(dirname "$token_file")"
    chmod 700 "$(dirname "$token_file")"
    "$TURSO" db tokens create "fuzzy-clinic-${slug}" --group > "$token_file"
    chmod 600 "$token_file"
    printf 'Token de grupo en %s (0600).\n' "$token_file"
}

if [[ "$DRY_RUN" -eq 1 ]]; then
    printf '== simulación (no se ejecuta nada) ==\n'
fi

for slug in "${SLUGS[@]}"; do
    provision_clinic "$slug"
done

if [[ "$CREAR_DIRECTORIO" -eq 1 ]]; then
    printf 'Provisionando directorio público (grupo %s)\n' "$GRUPO"
    asegurar_grupo "$GRUPO"
    if [[ "$DRY_RUN" -eq 1 ]]; then
        printf 'turso db create fuzzy-directory --group %s --wait\n' "$GRUPO"
    else
        "$TURSO" db create fuzzy-directory --group "$GRUPO" --wait
    fi
fi

if [[ "$DRY_RUN" -eq 0 ]]; then
    printf '\nSiguiente paso: aplica las migraciones con las URLs reales de\n'
    printf 'tools/turso-url.sh y el token de secrets/ (ver docs/entornos.md).\n'
fi

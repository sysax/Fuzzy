#!/usr/bin/env bash
# Pruebas de los scripts operativos de la Fase 0 sin tocar Turso.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

fallar() {
    printf 'FALLO: %s\n' "$1" >&2
    exit 1
}

# ---------------------------------------------------------------------------
# 1. Resolución y validación de URL real de Turso.
# ---------------------------------------------------------------------------
cat > "$TMP/turso" <<'SH'
#!/usr/bin/env bash
if [[ "${1:-}" == "db" && "${2:-}" == "show" ]]; then
    case "${3:-}" in
        fuzzy-directory)
            printf '%s\n' "${FAKE_TURSO_URL:-libsql://fuzzy-directory-demo.turso.io}"
            exit 0
            ;;
        fuzzy-broken)
            printf 'Error: database not found\n' >&2
            exit 1
            ;;
    esac
fi
exit 2
SH
chmod +x "$TMP/turso"

url="$(TURSO="$TMP/turso" "$ROOT/tools/turso-url.sh" fuzzy-directory)"
[[ "$url" == "libsql://fuzzy-directory-demo.turso.io" ]] || fallar "URL resuelta inesperada: $url"

url="$(TURSO="$TMP/turso" FAKE_TURSO_URL="libsql://fuzzy-directory-demo.turso.io/" \
    "$ROOT/tools/turso-url.sh" fuzzy-directory)"
[[ "$url" == "libsql://fuzzy-directory-demo.turso.io" ]] || fallar "la barra final no se normalizó: $url"

url="$("$ROOT/tools/turso-url.sh" --validar "https://fuzzy-directory-demo.turso.io/")"
[[ "$url" == "libsql://fuzzy-directory-demo.turso.io" ]] || fallar "validación https falló: $url"

url="$("$ROOT/tools/turso-url.sh" --validar "turso://fuzzy-directory-demo.turso.io")"
[[ "$url" == "libsql://fuzzy-directory-demo.turso.io" ]] || fallar "normalización turso:// falló: $url"

url="$(TURSO="$TMP/turso" FAKE_TURSO_URL="turso://fuzzy-directory-demo.turso.io" \
    "$ROOT/tools/turso-url.sh" fuzzy-directory)"
[[ "$url" == "libsql://fuzzy-directory-demo.turso.io" ]] || fallar "db show --url con turso:// no se normalizó: $url"

for mala in \
    "https://evil.example" \
    "libsql://fuzzy-directory-demo.turso.io?authToken=secreto" \
    "libsql://user:pass@fuzzy-directory-demo.turso.io" \
    "fuzzy-directory-demo.turso.io"; do
    if "$ROOT/tools/turso-url.sh" --validar "$mala" >/dev/null 2>&1; then
        fallar "se aceptó una URL inválida: $mala"
    fi
done

if TURSO="$TMP/turso" "$ROOT/tools/turso-url.sh" fuzzy-broken >/dev/null 2>&1; then
    fallar "se aceptó una base inexistente"
fi
if TURSO="$TMP/turso" "$ROOT/tools/turso-url.sh" "../inyeccion" >/dev/null 2>&1; then
    fallar "se aceptó un nombre de base inválido"
fi

# ---------------------------------------------------------------------------
# 2. Directorio: escapado SQL, reemplazo atómico y rechazo de entradas malas.
# ---------------------------------------------------------------------------
cat > "$TMP/clinicas.json" <<'JSON'
{
  "clinicas": [
    {
      "uuid": "11111111-1111-4111-8111-111111111111",
      "nombre": "Clínica O'Higgins",
      "ciudad": "Bogotá",
      "direccion": "Calle 'A' #1-2",
      "telefono": "+57 300 000 0000",
      "inbox_url": "https://inbox.example/insert",
      "inbox_token": "token'de'prueba",
      "zona_horaria": "America/Bogota",
      "activa": true,
      "updated_at": 1760000000000
    }
  ]
}
JSON

sql="$(TURSO="$TMP/no-existe" "$ROOT/tools/publish-directory.sh" \
    --archivo "$TMP/clinicas.json" --dry-run)"
printf '%s\n' "$sql" > "$TMP/directorio.sql"

python3 - "$ROOT/db/migrations/directory" "$TMP/directorio.sql" <<'PY'
import pathlib
import sqlite3
import sys

migrations = pathlib.Path(sys.argv[1])
sql = pathlib.Path(sys.argv[2]).read_text(encoding="utf-8")

conn = sqlite3.connect(":memory:")
for archivo in sorted(migrations.glob("*.sql")):
    conn.executescript(archivo.read_text(encoding="utf-8"))

conn.execute(
    "INSERT INTO clinicas_publicas "
    "(uuid, nombre, ciudad, direccion, telefono, inbox_url, inbox_token, activa, updated_at) "
    "VALUES ('99999999-9999-4999-8999-999999999999', 'Sede dada de baja', '', '', '', "
    "'https://inbox.example/vieja', 'token-viejo', 1, 1)"
)
conn.commit()
conn.executescript(sql)

filas = conn.execute(
    "SELECT uuid, nombre, direccion, inbox_token, zona_horaria FROM clinicas_publicas"
).fetchall()
assert filas == [
    (
        "11111111-1111-4111-8111-111111111111",
        "Clínica O'Higgins",
        "Calle 'A' #1-2",
        "token'de'prueba",
        "America/Bogota",
    )
], filas
PY

# La ejecución real entrega exactamente el mismo SQL a `turso db shell`.
cat > "$TMP/turso-publish" <<'SH'
#!/usr/bin/env bash
if [[ "${1:-}" != "db" || "${2:-}" != "shell" || "${3:-}" != "fuzzy-directory" ]]; then
    printf 'Argumentos inesperados para turso: %s\n' "$*" >&2
    exit 2
fi
printf '%s\n' "${4:-}" > "$CAPTURED_SQL"
SH
chmod +x "$TMP/turso-publish"
CAPTURED_SQL="$TMP/capturado.sql" TURSO="$TMP/turso-publish" \
    "$ROOT/tools/publish-directory.sh" --archivo "$TMP/clinicas.json" >/dev/null
diff -u "$TMP/directorio.sql" "$TMP/capturado.sql" \
    || fallar "la ejecución real no envió el SQL esperado"

# La ruta de CI usa URL + token de base del directorio, sin depender de TURSO_API_TOKEN.
cat > "$TMP/turso-url-publish" <<'SH'
#!/usr/bin/env bash
if [[ "${1:-}" != "db" || "${2:-}" != "shell" ]]; then
    printf 'Argumentos inesperados para turso: %s\n' "$*" >&2
    exit 2
fi
printf '%s\n' "${3:-}" > "$CAPTURED_URL"
SH
chmod +x "$TMP/turso-url-publish"
CAPTURED_URL="$TMP/url-destino" \
TURSO_DIRECTORY_URL="https://fuzzy-directory-demo.turso.io/" \
TURSO_DATABASE_TOKEN="token-de-prueba" \
TURSO="$TMP/turso-url-publish" \
    "$ROOT/tools/publish-directory.sh" --archivo "$TMP/clinicas.json" >/dev/null
grep -Fx "libsql://fuzzy-directory-demo.turso.io?authToken=token-de-prueba" \
    "$TMP/url-destino" >/dev/null \
    || fallar "la ruta URL+token no construyó el destino esperado"

if TURSO_DIRECTORY_URL="https://fuzzy-directory-demo.turso.io/" \
    TURSO_DATABASE_TOKEN="" \
    TURSO="$TMP/turso-url-publish" \
    "$ROOT/tools/publish-directory.sh" --archivo "$TMP/clinicas.json" >/dev/null 2>&1; then
    fallar "se publicó una URL sin token"
fi

if TURSO_DIRECTORY_URL="https://evil.example" \
    TURSO_DATABASE_TOKEN="token-de-prueba" \
    TURSO="$TMP/turso-url-publish" \
    "$ROOT/tools/publish-directory.sh" --archivo "$TMP/clinicas.json" >/dev/null 2>&1; then
    fallar "se aceptó una URL de directorio fuera de Turso"
fi


cat > "$TMP/mala.json" <<'JSON'
{"clinicas": [{"uuid": "no-es-un-uuid", "nombre": "X", "inbox_url": "https://x", "inbox_token": "t"}]}
JSON
if TURSO="$TMP/no-existe" "$ROOT/tools/publish-directory.sh" \
    --archivo "$TMP/mala.json" --dry-run >/dev/null 2>&1; then
    fallar "se aceptó un directorio con uuid inválido"
fi

# ---------------------------------------------------------------------------
# 3. Provisionamiento: el dry-run ya no inventa hostnames `libsql://<base>`.
# ---------------------------------------------------------------------------
plan="$("$ROOT/tools/provision-production.sh" --slug aurora --nombre "Clínica O'Higgins" --dry-run)"
if grep -q 'libsql://fuzzy-clinic-aurora?' <<<"$plan"; then
    fallar "provision-production.sh sigue usando un hostname inexistente"
fi
if ! grep -q 'turso-url.sh' <<<"$plan"; then
    fallar "el plan de provisión no indica cómo resolver la URL real"
fi

plan="$("$ROOT/tools/provision-clinic.sh" --group fuzzy-staging --slug staging-1 \
    --directorio --dry-run)"
grep -q 'turso db create fuzzy-clinic-staging-1 --group fuzzy-staging --wait' <<<"$plan" \
    || fallar "el plan de staging no crea la base de clínica en el grupo indicado"
grep -q 'turso db create fuzzy-directory --group fuzzy-staging --wait' <<<"$plan" \
    || fallar "el plan de staging no crea el directorio en el grupo indicado"
grep -q 'secrets/clinic-staging-1.token' <<<"$plan" \
    || fallar "el plan de staging no deja el token en secrets/"

printf 'Scripts operativos OK.\n'

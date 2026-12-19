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

# La ruta de CI envía el SQL en una sola petición Hrana v2 usando URL + token
# de base del directorio, sin depender de TURSO_API_TOKEN ni de la CLI.
PYTHONDONTWRITEBYTECODE=1 python3 - "$ROOT/tools/publish-directory.py" "$TMP/clinicas.json" "$TMP/directorio.sql" <<'PY'
import importlib.util
import io
import json
import pathlib
import sys

spec = importlib.util.spec_from_file_location("publish_directory", sys.argv[1])
mod = importlib.util.module_from_spec(spec)
spec.loader.exec_module(mod)

sentencias = mod.construir_sentencias(sys.argv[2])
assert mod.sql_desde(sentencias) == pathlib.Path(sys.argv[3]).read_text(encoding="utf-8")

capturado = {}


class Respuesta(io.BytesIO):
    status = 200


def opener(peticion, timeout=0):
    capturado["url"] = peticion.full_url
    capturado["metodo"] = peticion.get_method()
    capturado["auth"] = peticion.get_header("Authorization")
    capturado["tipo"] = peticion.get_header("Content-type")
    capturado["cuerpo"] = json.loads(peticion.data.decode("utf-8"))
    return Respuesta(
        json.dumps(
            {"baton": None, "results": [{"type": "ok"} for _ in sentencias]}
        ).encode("utf-8")
    )


mod.publicar(
    "libsql://fuzzy-directory-demo.turso.io",
    "token-de-prueba",
    sentencias,
    opener=opener,
)
assert capturado["url"] == "https://fuzzy-directory-demo.turso.io/v2/pipeline", capturado
assert capturado["metodo"] == "POST", capturado
assert capturado["auth"] == "Bearer token-de-prueba", capturado
assert capturado["tipo"] == "application/json", capturado
assert capturado["cuerpo"]["baton"] is None
peticiones = capturado["cuerpo"]["requests"]
assert len(peticiones) == len(sentencias)
assert all(p.get("type") == "execute" for p in peticiones)
assert [p["stmt"]["sql"] for p in peticiones] == sentencias


class RespuestaError(io.BytesIO):
    status = 200


def opener_error(peticion, timeout=0):
    return RespuestaError(
        json.dumps(
            {
                "baton": None,
                "results": [
                    {"type": "ok"},
                    {"type": "error", "error": {"message": "boom"}},
                ]
                + [{"type": "ok"} for _ in sentencias[2:]],
            }
        ).encode("utf-8")
    )


try:
    mod.publicar(
        "libsql://fuzzy-directory-demo.turso.io",
        "token-de-prueba",
        sentencias,
        opener=opener_error,
    )
    raise AssertionError("se aceptó una respuesta con error de Turso")
except mod.PublicacionError as error:
    assert "boom" in str(error), error


for mala_url in (
    "libsql://evil.example",
    "https://fuzzy-directory-demo.turso.io",
    "libsql://fuzzy-directory-demo.turso.io?authToken=x",
):
    try:
        mod.publicar(mala_url, "token-de-prueba", sentencias, opener=opener)
        raise AssertionError(f"se aceptó URL inválida: {mala_url}")
    except mod.PublicacionError:
        pass
PY

if TURSO_DIRECTORY_URL="libsql://fuzzy-directory-demo.turso.io" \
    TURSO_DATABASE_TOKEN="" \
    "$ROOT/tools/publish-directory.sh" --archivo "$TMP/clinicas.json" >/dev/null 2>&1; then
    fallar "se publicó una URL sin token"
fi

if TURSO_DIRECTORY_URL="libsql://fuzzy-directory-demo.turso.io" \
    TURSO_DATABASE_TOKEN="token con espacios" \
    "$ROOT/tools/publish-directory.sh" --archivo "$TMP/clinicas.json" >/dev/null 2>&1; then
    fallar "se aceptó un token con caracteres inválidos"
fi

if TURSO_DIRECTORY_URL="https://evil.example" \
    TURSO_DATABASE_TOKEN="token-de-prueba" \
    "$ROOT/tools/publish-directory.sh" --archivo "$TMP/clinicas.json" >/dev/null 2>&1; then
    fallar "se aceptó una URL de directorio fuera de Turso"
fi

if TURSO_DIRECTORY_URL="" \
    TURSO_DATABASE_TOKEN="token-de-prueba" \
    "$ROOT/tools/publish-directory.sh" --archivo "$TMP/clinicas.json" >/dev/null 2>&1; then
    fallar "se publicó sin URL de directorio"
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
grep -q 'Ajustes → Sincronización' <<<"$plan" \
    || fallar "el plan de provisión no indica guardar el token en la UI"
grep -q -- '--borrar-token' <<<"$plan" \
    || fallar "el plan de provisión no indica cómo borrar el token temporal"

printf 'token-temporal\n' > "$TMP/produccion-aurora.token"
"$ROOT/tools/provision-production.sh" --slug aurora \
    --token-file "$TMP/produccion-aurora.token" --borrar-token >/dev/null
if [[ -e "$TMP/produccion-aurora.token" ]]; then
    fallar "--borrar-token no borró el token temporal"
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

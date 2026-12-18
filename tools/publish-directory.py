#!/usr/bin/env python3
"""Publica directory/clinicas.json en Turso en una sola transacción.

Genera el SQL escapado, valida la URL y envía todas las sentencias en una
única petición al endpoint Hrana v2 (`/v2/pipeline`). Cada sentencia de
`turso db shell` se ejecuta en su propia conexión, así que `BEGIN`/`COMMIT`
separados no forman una transacción; la petición única sí conserva la
transacción y evita que una publicación quede a medias.
"""

import argparse
import json
import os
import pathlib
import re
import sys
import urllib.error
import urllib.parse
import urllib.request
import uuid

ROOT = pathlib.Path(__file__).resolve().parent.parent
ARCHIVO_POR_DEFECTO = ROOT / "directory" / "clinicas.json"
HOST_RE = re.compile(r"^(?=.{1,253}$)([a-z0-9]([a-z0-9-]{0,61}[a-z0-9])?\.)+turso\.io$")
TOKEN_RE = re.compile(r"^[A-Za-z0-9._~-]+$")


class DirectorioInvalido(Exception):
    pass


class PublicacionError(Exception):
    pass


def fallar(mensaje):
    raise DirectorioInvalido(mensaje)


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


def construir_sentencias(ruta):
    try:
        with open(ruta, encoding="utf-8") as archivo:
            data = json.load(archivo)
    except (OSError, json.JSONDecodeError) as error:
        fallar(f"Directorio inválido: {error}")

    clinicas = data.get("clinicas") if isinstance(data, dict) else data
    if not isinstance(clinicas, list):
        fallar("El directorio debe tener una lista 'clinicas'.")

    sentencias = [
        "BEGIN",
        "DELETE FROM clinicas_publicas",
    ]

    for indice, clinica in enumerate(clinicas):
        if not isinstance(clinica, dict):
            fallar(f"la clínica #{indice + 1} no es un objeto.")
        try:
            uuid_txt = str(uuid.UUID(str(clinica.get("uuid", ""))))
        except (ValueError, AttributeError):
            fallar(f"la clínica #{indice + 1} tiene un uuid inválido.")

        nombre = texto(clinica.get("nombre"), "nombre", requerido=True)
        ciudad = texto(clinica.get("ciudad"), "ciudad")
        direccion = texto(clinica.get("direccion"), "direccion")
        telefono = texto(clinica.get("telefono"), "telefono")
        inbox_url = texto(clinica.get("inbox_url"), "inbox_url", requerido=True)
        inbox_token = texto(clinica.get("inbox_token"), "inbox_token", requerido=True)
        zona = texto(
            clinica.get("zona_horaria") or "America/Bogota",
            "zona_horaria",
            requerido=True,
        )
        activa = booleano(clinica.get("activa", True), "activa")
        updated_at = entero(clinica.get("updated_at", 0), "updated_at")

        sentencias.append(
            "INSERT INTO clinicas_publicas "
            "(uuid, nombre, ciudad, direccion, telefono, inbox_url, inbox_token, "
            "activa, updated_at, zona_horaria) VALUES "
            f"('{uuid_txt}', {nombre}, {ciudad}, {direccion}, {telefono}, "
            f"{inbox_url}, {inbox_token}, {activa}, {updated_at}, {zona})"
        )

    sentencias.append("COMMIT")
    return sentencias


def sql_desde(sentencias):
    return "\n".join(f"{sentencia};" for sentencia in sentencias) + "\n"


def host_de_url(url):
    try:
        partes = urllib.parse.urlsplit(url)
    except ValueError as error:
        raise PublicacionError(f"URL de Turso inválida: {error}") from error
    if (
        partes.scheme != "libsql"
        or partes.username is not None
        or partes.password is not None
        or partes.query
        or partes.fragment
        or partes.path not in ("", "/")
    ):
        raise PublicacionError("URL de Turso inválida: se esperaba libsql://<host>.turso.io")
    host = (partes.hostname or "").lower()
    if partes.port is not None or not HOST_RE.match(host):
        raise PublicacionError("URL de Turso inválida: el host debe terminar en .turso.io")
    return host


def validar_token(token):
    if not token or not TOKEN_RE.match(token):
        raise PublicacionError("El token del directorio falta o tiene caracteres inválidos.")
    return token


def publicar(url, token, sentencias, opener=None):
    host = host_de_url(url)
    validar_token(token)
    endpoint = f"https://{host}/v2/pipeline"
    cuerpo = {
        "baton": None,
        "requests": [
            {"type": "execute", "stmt": {"sql": sentencia}}
            for sentencia in sentencias
        ],
    }
    datos = json.dumps(cuerpo, separators=(",", ":")).encode("utf-8")
    peticion = urllib.request.Request(
        endpoint,
        data=datos,
        headers={
            "Authorization": f"Bearer {token}",
            "Content-Type": "application/json",
            "Accept": "application/json",
        },
        method="POST",
    )
    abrir = opener or urllib.request.urlopen
    try:
        with abrir(peticion, timeout=30) as respuesta:
            estado = respuesta.status
            contenido = respuesta.read()
    except urllib.error.HTTPError as error:
        detalle = error.read(512).decode("utf-8", "replace")
        raise PublicacionError(
            f"Turso respondió HTTP {error.code}: {detalle}"
        ) from error
    except (urllib.error.URLError, TimeoutError, OSError) as error:
        raise PublicacionError(f"No se pudo contactar a Turso: {error}") from error

    if estado != 200:
        raise PublicacionError(f"Turso respondió HTTP {estado}.")
    try:
        resultado = json.loads(contenido)
    except (json.JSONDecodeError, UnicodeDecodeError) as error:
        raise PublicacionError("Respuesta de Turso no es JSON válido.") from error

    resultados = resultado.get("results") if isinstance(resultado, dict) else None
    if not isinstance(resultados, list) or len(resultados) != len(sentencias):
        raise PublicacionError("Respuesta de Turso incompleta.")
    for indice, item in enumerate(resultados):
        if not isinstance(item, dict) or item.get("type") != "ok":
            error = item.get("error") if isinstance(item, dict) else None
            mensaje = error.get("message") if isinstance(error, dict) else None
            raise PublicacionError(
                f"Turso rechazó la sentencia #{indice + 1}: {mensaje or item}"
            )
    return resultado


def main(argv=None):
    parser = argparse.ArgumentParser(add_help=True)
    parser.add_argument("--archivo", default=str(ARCHIVO_POR_DEFECTO))
    parser.add_argument("--dry-run", action="store_true")
    args = parser.parse_args(argv)

    try:
        sentencias = construir_sentencias(args.archivo)
        if args.dry_run:
            sys.stdout.write(sql_desde(sentencias))
            return 0
        url = os.environ.get("TURSO_DIRECTORY_URL", "")
        token = os.environ.get("TURSO_DATABASE_TOKEN", "")
        publicar(url, token, sentencias)
    except (DirectorioInvalido, PublicacionError) as error:
        print(f"Error: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())

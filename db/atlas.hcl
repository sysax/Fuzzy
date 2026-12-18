# Entornos locales de Atlas.
#
# Los entornos remotos (staging y producción) se añaden en la fase 2 leyendo la
# URL y el token de variables de entorno. Aquí no se escriben credenciales.
#
# Uso, desde la raíz del repositorio:
#   atlas migrate apply --config file://db/atlas.hcl --env clinic
#   atlas migrate validate --dir file://db/migrations/clinic

env "clinic" {
  url = "sqlite://db/local/clinic.db"
  migration {
    dir = "file://db/migrations/clinic"
  }
}

env "portal" {
  url = "sqlite://db/local/portal.db"
  migration {
    dir = "file://db/migrations/portal"
  }
}

env "inbox" {
  url = "sqlite://db/local/inbox.db"
  migration {
    dir = "file://db/migrations/inbox"
  }
}

env "directory" {
  url = "sqlite://db/local/directory.db"
  migration {
    dir = "file://db/migrations/directory"
  }
}

# Entornos remotos de staging (Fase 0/2). La URL real de cada base se resuelve
# con `tools/turso-url.sh` y se inyecta por CLI
# (`--url "$(tools/turso-url.sh <base>)?authToken=<token>"`). Los valores de
# abajo son marcadores: sin `--url` no sirven porque Turso usa un hostname
# propio por base.
# Producción se incorpora en la fase 10 (ver docs/PLAN.md §10).

env "staging-clinic" {
  url = "libsql://fuzzy-clinic-staging-1"
  migration {
    dir = "file://db/migrations/clinic"
  }
}

env "staging-portal" {
  url = "libsql://fuzzy-portal-staging"
  migration {
    dir = "file://db/migrations/portal"
  }
}

env "staging-inbox" {
  url = "libsql://fuzzy-inbox-staging-1"
  migration {
    dir = "file://db/migrations/inbox"
  }
}

env "staging-directory" {
  url = "libsql://fuzzy-directory"
  migration {
    dir = "file://db/migrations/directory"
  }
}

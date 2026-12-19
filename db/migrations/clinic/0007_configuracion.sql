-- 0007 — Configuración operativa del nodo (fase 1 de producción).
--
-- Solo datos no secretos: URL de la base de la clínica, URL del buzón, `org`
-- de Turso y `slug` de la sede. Los tokens viven en el llavero del sistema
-- (`SecretStore`), nunca aquí, en QSettings, en logs ni en Git.
--
-- Idempotente: `CREATE TABLE IF NOT EXISTS` permite volver a ejecutar el
-- archivo sobre una base que ya la tiene (por ejemplo, al reproducir un
-- incidente) sin romper.

CREATE TABLE IF NOT EXISTS configuracion (
    clave          TEXT    PRIMARY KEY,
    valor          TEXT    NOT NULL,
    actualizado_at INTEGER NOT NULL
);

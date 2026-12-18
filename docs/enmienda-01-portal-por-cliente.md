# Enmienda 1 — Modelo de portal por cliente

**Estado:** adoptada el 2026-10-23.
**Modifica:** [`flujo-de-trabajo-profesional-con-turso-cli-git-pruebas-locales-y-despliegue.md`](./flujo-de-trabajo-profesional-con-turso-cli-git-pruebas-locales-y-despliegue.md).
**No la sustituye.** El protocolo de trabajo (ramas, migraciones, pruebas, CI/CD, runbook) sigue vigente tal como está; cambia la topología de datos y lo que se despliega.

---

## 1. Motivo

El documento describe una arquitectura correcta para el personal: cada clínica tiene un máster local, Turso es la convergencia y el móvil sincroniza por LAN. No cubre el requisito de que el **dueño de la mascota** consulte su historial y reserve citas desde su casa.

Turso no tiene autorización por fila: un token se limita por grupo, base, tabla, acción y caducidad. Dar al móvil un token de la base de la clínica equivaldría a entregarle la historia clínica de todos los clientes.

La solución adoptada es **una base por cliente** con una proyección de solo sus datos, y un buzón de solo inserción para la primera visita. Con eso el móvil no necesita LAN, el nodo no se expone a internet y Turso sigue siendo la única pieza compartida.

---

## 2. Cambios por sección

| Sección | Cambio |
|---|---|
| **§2 Arquitectura de entornos** | Staging y producción dejan de ser "una base por entorno". Cada clínica tiene un **grupo Turso** con `fuzzy-clinic-<uuid>`, `fuzzy-inbox-<uuid>` y N `fuzzy-portal-<cuenta>`, bajo **una cuenta Turso propia de la clínica**. El entorno local sigue siendo el SQLite embebido. |
| **§3 Requisitos** | Sin cambios de toolchain. Se añade la Platform API de Turso para crear y rotar bases desde el nodo. |
| **§4 Estructura del repositorio** | Se mantienen `fuzzy_core/`, `fuzzy_desktop/`, `fuzzy_mobile/`, `db/`, `tools/`, `tests/`. Se añade `fuzzy_server/` (módulo servidor enlazado en el desktop), `fuzzy_admin/` (CLI de operador) y `directory/clinicas.json`. |
| **§6 Migraciones** | Cuatro esquemas versionados por separado: `clinic`, `portal`, `inbox`, `directory`. El portal lleva `portal_meta.version` y se migra de forma perezosa antes de proyectar. `0001_init` crea los cuatro. |
| **§9 Vincular los proyectos remotos** | **Cambio de regla.** El móvil nunca lleva el token de la base de la clínica — eso se mantiene — pero sí lleva un token **limitado a su propio portal**, por tabla y con caducidad. La regla completa queda en §3 de esta enmienda. |
| **§10 Despliegue a staging** | El smoke test incluye: crear una clínica con `provision-clinic.sh`, emparejar un móvil de prueba, leer el portal, insertar una solicitud y consumirla en el nodo. No hay servicio que desplegar. |
| **§11 CI/CD** | Jobs: `schema` (cuatro esquemas), `qt-build`, `portal` (proyección y aislamiento), `contract` (compatibilidad de portal). Se añade la publicación del directorio. El despliegue a producción sigue siendo un runbook por clínica. |
| **§14 Compatibilidad del protocolo** | Pasa de dos contratos a **tres**: nodo ↔ Turso, app ↔ portal, y app ↔ buzón. `proto_version` en los tres; el portal tolera clientes N versiones atrás. |
| **§15 Sembrado** | El seed sigue siendo el paquete del máster. Los portales **no se siembran**: se derivan del máster y se pueden reconstruir. |
| **§16 Runbook del máster** | Se añaden: alta de la cuenta Turso de la clínica, rotación y borrado de portales, publicación del directorio y verificación de que ningún token de clínica viaja en el móvil. |
| **§17/18 Gates y errores** | Gates nuevos: proyección sin `uuid` ajenos, buzón de un solo sentido, token de portal sin acceso a la clínica, bootstrap único, último Admin protegido. Errores nuevos: incluir tokens de Turso en la app, filtrar el esquema completo al portal, abrir lectura en el buzón. |

---

## 3. Regla de credenciales (sustituye a la de §9)

> Un cliente de Turso por consumidor, con el alcance mínimo:
>
> - El **nodo** usa un token de grupo de su clínica (datos) y un token de plataforma (crear y rotar bases). Ambos viven en el keyring del sistema operativo y nunca salen del equipo.
> - La **app del dueño** usa un token limitado a **su** base de portal, con permisos por tabla: lectura general, inserción en `solicitudes_cita`, actualización de `perfil` y de `mascota_fotos`. Caduca a los 365 días y se guarda cifrado con una clave derivada de la contraseña.
> - La **app antes del alta** usa un token de inserción sobre `altas` del buzón de la clínica elegida. No puede leer nada.
> - El token de la base de la clínica **jamás** se embebe en un cliente.

---

## 4. Decisiones nuevas

| ID | Decisión |
|---|---|
| D21 | Buzón de solo inserción para reservar antes de la primera visita; confirmación telefónica. |
| D22 | Directorio público de clínicas publicado por CI. |
| D23 | Token de portal de larga duración, cifrado con la contraseña; revocación por rotación o borrado; caché local con límites documentados. |
| D24 | Proyección con esquema reducido, no copia filtrada del esquema completo. |

---

## 5. Lo que no cambia

- Git como fuente de verdad del código y las migraciones; Atlas para reproducir y aplicar el esquema.
- El runner de migraciones embebido en el desktop.
- La reproducibilidad local: `tools/db-rebuild.sh` debe reconstruir los cuatro esquemas desde cero.
- El modelo de ramas, PR, gates y runbook por sede.
- La regla de no usar datos personales reales en local ni en staging.
- La prohibición de secretos en Git y en binarios.
- El bootstrap por instalación y la recuperación del último Admin por CLI.
- Los cuatro roles fijos y la creación de personal por el Admin.

---

## 6. Consecuencia operativa

Cada clínica necesita:

1. Una cuenta Turso propia (plan gratuito o de pago según el número de clientes con app).
2. Un comando de alta: `tools/provision-clinic.sh`, que crea el grupo, las bases, los tokens y registra la clínica en el directorio.
3. Un procedimiento de baja: exportar el máster, borrar los portales y retirar la entrada del directorio.

El proveedor no custodia datos clínicos ni tokens de organización: solo publica el directorio y el código.

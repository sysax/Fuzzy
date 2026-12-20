#include "sync/SyncController.h"

#include "fuzzy/core/BuzonService.h"
#include "fuzzy/core/ConfiguracionStore.h"
#include "fuzzy/core/PortalBaseStore.h"
#include "fuzzy/core/PortalProjector.h"
#include "fuzzy/core/PortalProvisioner.h"
#include "fuzzy/core/PortalTokenService.h"
#include "fuzzy/core/SolicitudCitaService.h"
#include "fuzzy/core/SyncEngine.h"
#include "fuzzy/core/SyncEntities.h"
#include "fuzzy/core/TursoHttpExecutor.h"
#include "fuzzy/core/Uuid.h"

#include <QRegularExpression>
#include <QStringList>
#include <QVariant>
#include <QVariantMap>

namespace fuzzy::desktop {

namespace {

using fuzzy::core::ConfiguracionStore;
using fuzzy::core::ExecResult;
using fuzzy::core::IQueryExecutor;
using fuzzy::core::SyncEngine;
using fuzzy::core::TursoHttpExecutor;

constexpr auto kClinicUrl = "sync.clinic_url";
constexpr auto kInboxUrl = "sync.inbox_url";
constexpr auto kOrg = "sync.org";
constexpr auto kSlug = "sync.slug";
constexpr auto kUltimaSync = "sync.ultima_sync";

bool urlConHostValido(const QString& resto)
{
    static const QRegularExpression host(
        QStringLiteral("^[A-Za-z0-9](?:[A-Za-z0-9.-]*[A-Za-z0-9])?(?::[0-9]{1,5})?$"));
    return host.match(resto).hasMatch();
}

bool textoCortoValido(const QString& valor)
{
    static const QRegularExpression patron(QStringLiteral("^[A-Za-z0-9._-]{0,100}$"));
    return patron.match(valor).hasMatch();
}

QString tiempoRelativo(qint64 ms)
{
    if (ms <= 0) {
        return QStringLiteral("Nunca");
    }
    const qint64 transcurrido = qMax<qint64>(0, QDateTime::currentMSecsSinceEpoch() - ms);
    const qint64 segundos = transcurrido / 1000;
    if (segundos < 60) {
        return QStringLiteral("hace %1 s").arg(segundos);
    }
    const qint64 minutos = segundos / 60;
    if (minutos < 60) {
        return QStringLiteral("hace %1 min").arg(minutos);
    }
    const qint64 horas = minutos / 60;
    if (horas < 24) {
        return QStringLiteral("hace %1 h").arg(horas);
    }
    return QStringLiteral("hace %1 d").arg(horas / 24);
}

} // namespace

SyncController::SyncController(IQueryExecutor& local, fuzzy::core::SecretStore& secretos,
                               fuzzy::core::PortalBaseStore* bases, FabricaEjecutor fabrica,
                               QObject* parent)
    : QObject(parent), local_(local), secretos_(secretos), bases_(bases),
      fabrica_(std::move(fabrica))
{
    if (!fabrica_) {
        // La organización/slug se guardan para la API de plataforma (fase 2);
        // `/v1/execute` sobre una base Turso no admite query string (`?org=`
        // devuelve 400 en AWS), así que el ejecutor de datos va sin ella.
        fabrica_ = [](const QString& url, const QString& token, const QString&) {
            return std::make_unique<TursoHttpExecutor>(url, token);
        };
    }

    timer_.setInterval(60000);
    connect(&timer_, &QTimer::timeout, this, &SyncController::sincronizarAhora);

    cargar();
}

QString SyncController::estadoTexto() const
{
    if (estado_ == QLatin1String("sin_configurar")) {
        return QStringLiteral("Sin configurar");
    }
    if (estado_ == QLatin1String("pendiente")) {
        return QStringLiteral("Pendiente de sincronizar");
    }
    if (estado_ == QLatin1String("sincronizando")) {
        return QStringLiteral("Sincronizando…");
    }
    if (estado_ == QLatin1String("sincronizado")) {
        return QStringLiteral("Sincronizado");
    }
    if (estado_ == QLatin1String("parcial")) {
        return QStringLiteral("Sincronizado con avisos");
    }
    if (estado_ == QLatin1String("sin_red")) {
        return QStringLiteral("Sin conexión");
    }
    if (estado_ == QLatin1String("sin_acceso")) {
        return QStringLiteral("Acceso denegado");
    }
    if (estado_ == QLatin1String("sin_llavero")) {
        return QStringLiteral("Sin llavero");
    }
    return QStringLiteral("Error");
}

QString SyncController::ultimaSync() const
{
    return tiempoRelativo(ultimaSyncMs_);
}

bool SyncController::configurado() const
{
    return !clinicUrl_.isEmpty() && !inboxUrl_.isEmpty() && tokenConfigurado_;
}

QString SyncController::clinicaUuid() const
{
    const auto filas =
        local_.query(QStringLiteral("SELECT uuid FROM clinicas ORDER BY id LIMIT 1"));
    if (filas.empty() || filas.front().values.empty()) {
        return {};
    }
    return filas.front().values.front().toString();
}

bool SyncController::requiereEdicion()
{
    if (puedeEditar_) {
        return true;
    }
    error_ = QStringLiteral("Solo un administrador puede cambiar la sincronización.");
    emit estadoCambiado();
    return false;
}

void SyncController::asignarEstado(const QString& estado, const QString& error)
{
    estado_ = estado;
    error_ = error;
    sincronizando_ = false;
    refrescarContadores();
    emit estadoCambiado();
}

void SyncController::refrescarConfiguracion()
{
    const ConfiguracionStore config(local_);
    clinicUrl_ = config.leer(QString::fromLatin1(kClinicUrl));
    inboxUrl_ = config.leer(QString::fromLatin1(kInboxUrl));
    org_ = config.leer(QString::fromLatin1(kOrg));
    slug_ = config.leer(QString::fromLatin1(kSlug));
    const qint64 guardada = config.leer(QString::fromLatin1(kUltimaSync)).toLongLong();
    if (guardada > 0) {
        ultimaSyncMs_ = guardada;
    }

    nombreLlavero_ = secretos_.nombreBackend();
    llaveroDisponible_ = secretos_.disponible();
    recargarTokenConfigurado();
}

void SyncController::recargarTokenConfigurado()
{
    tokenConfigurado_ = false;
    if (!llaveroDisponible_) {
        return;
    }
    const QString uuid = clinicaUuid();
    if (uuid.isEmpty()) {
        return;
    }
    QString error;
    const QString token = secretos_.leer(fuzzy::core::claves::tokenClinica(uuid), &error);
    tokenConfigurado_ = error.isEmpty() && !token.isEmpty();
}

void SyncController::refrescarContadores()
{
    // Se cuentan las filas marcadas 'pendiente' en cada entidad sincronizable:
    // así el panel muestra cambios sin esperar a que el motor llene el outbox.
    pendientes_ = 0;
    for (const fuzzy::core::EntidadSync& entidad : fuzzy::core::entidadesSync()) {
        const auto filas = local_.query(
            QStringLiteral("SELECT count(*) FROM %1 WHERE sync_state = 'pendiente'")
                .arg(entidad.tabla));
        if (!filas.empty() && !filas.front().values.empty()) {
            pendientes_ +=
                static_cast<int>(filas.front().values.front().toLongLong());
        }
    }

    // Estado por portal para la UI y para el contador de solicitudes
    // pendientes. Los portales revocados no se abren ni se procesan.
    solicitudesPendientes_ = 0;
    QVariantList lista;
    const auto filas = local_.query(QStringLiteral(
        "SELECT p.uuid, cl.nombre_completo, p.url, p.estado, "
        "       COALESCE(p.ultima_sync_at, 0) "
        "FROM portales p "
        "JOIN cuentas cu ON cu.id = p.cuenta_id "
        "JOIN clientes cl ON cl.id = p.cliente_id "
        "WHERE p.deleted_at IS NULL "
        "ORDER BY cl.nombre_completo, p.id"));
    for (const auto& fila : filas) {
        if (fila.values.size() < 5) {
            continue;
        }
        const QString uuid = fila.values.at(0).toString();
        const QString estado = fila.values.at(3).toString();
        int pendientesPortal = 0;
        if (bases_ != nullptr && estado == QLatin1String("activo")) {
            auto base = bases_->abrir(uuid);
            if (base) {
                const auto conteo = base->query(QStringLiteral(
                    "SELECT count(*) FROM solicitudes_cita "
                    "WHERE estado = 'Pendiente' AND deleted_at IS NULL"));
                if (!conteo.empty() && !conteo.front().values.empty()) {
                    pendientesPortal =
                        static_cast<int>(conteo.front().values.front().toLongLong());
                }
            }
        }
        solicitudesPendientes_ += pendientesPortal;

        const qint64 ultima = fila.values.at(4).toLongLong();
        QVariantMap item;
        item.insert(QStringLiteral("uuid"), uuid);
        item.insert(QStringLiteral("cliente"), fila.values.at(1).toString());
        item.insert(QStringLiteral("url"), fila.values.at(2).toString());
        item.insert(QStringLiteral("estado"), estado);
        item.insert(QStringLiteral("ultimaSyncMs"), ultima);
        item.insert(QStringLiteral("ultimaProyeccion"), tiempoRelativo(ultima));
        item.insert(QStringLiteral("solicitudesPendientes"), pendientesPortal);
        item.insert(QStringLiteral("solicitudesProcesadas"),
                    procesadasPortales_.value(uuid, 0));
        item.insert(QStringLiteral("filasProyectadas"), filasPortales_.value(uuid, 0));
        item.insert(QStringLiteral("error"), errorPortales_.value(uuid));
        lista.append(item);
    }
    portales_ = lista;
    emit portalesCambiados();
}

void SyncController::cargar()
{
    refrescarConfiguracion();
    refrescarContadores();

    if (!llaveroDisponible_) {
        estado_ = QStringLiteral("sin_llavero");
        error_ = QStringLiteral("El llavero del sistema no está disponible; el token del nodo no "
                                "se puede leer ni guardar.");
    } else if (!configurado()) {
        estado_ = QStringLiteral("sin_configurar");
    } else if (estado_ == QLatin1String("sin_configurar")
               || estado_ == QLatin1String("sin_llavero")) {
        estado_ = QStringLiteral("pendiente");
    }

    emit configuracionCambiada();
    emit estadoCambiado();
}

void SyncController::iniciar()
{
    if (!timer_.isActive()) {
        timer_.start();
    }
    if (configurado() && estado_ != QLatin1String("sincronizando")) {
        sincronizarAhora();
    }
}

void SyncController::detener()
{
    timer_.stop();
}

void SyncController::setPuedeEditar(bool permitir)
{
    if (puedeEditar_ == permitir) {
        return;
    }
    puedeEditar_ = permitir;
    emit configuracionCambiada();
}

QString SyncController::normalizarUrl(const QString& url)
{
    QString texto = url.trimmed();
    while (texto.endsWith(QLatin1Char('/'))) {
        texto.chop(1);
    }
    const int separador = texto.indexOf(QStringLiteral("://"));
    if (separador <= 0) {
        return {};
    }
    QString esquema = texto.left(separador).toLower();
    if (esquema == QLatin1String("turso")) {
        esquema = QStringLiteral("libsql");
    }
    if (esquema != QLatin1String("libsql") && esquema != QLatin1String("https")) {
        return {};
    }
    const QString resto = texto.mid(separador + 3);
    if (!urlConHostValido(resto)) {
        return {};
    }
    return QStringLiteral("libsql://") + resto;
}

void SyncController::guardarConfiguracion(const QString& clinicUrl, const QString& inboxUrl,
                                          const QString& org, const QString& slug)
{
    if (!requiereEdicion()) {
        return;
    }

    const QString clinica = normalizarUrl(clinicUrl);
    if (clinica.isEmpty()) {
        asignarEstado(estado_, QStringLiteral(
            "La URL de la clínica debe ser libsql://<host>.turso.io o https://<host>."));
        return;
    }
    const QString buzon = normalizarUrl(inboxUrl);
    if (buzon.isEmpty()) {
        asignarEstado(estado_, QStringLiteral(
            "La URL del buzón debe ser libsql://<host>.turso.io o https://<host>."));
        return;
    }
    const QString orgLimpia = org.trimmed();
    const QString slugLimpio = slug.trimmed();
    if (!textoCortoValido(orgLimpia) || !textoCortoValido(slugLimpio)) {
        asignarEstado(estado_, QStringLiteral(
            "La organización y el slug solo admiten letras, dígitos, punto, guion y guion bajo."));
        return;
    }

    ConfiguracionStore config(local_);
    if (!config.disponible()) {
        asignarEstado(QStringLiteral("error"),
                      QStringLiteral("Falta la tabla de configuración (migración 0007)."));
        return;
    }

    QString detalle;
    const QList<QPair<QString, QString>> valores = {
        {QString::fromLatin1(kClinicUrl), clinica},
        {QString::fromLatin1(kInboxUrl), buzon},
        {QString::fromLatin1(kOrg), orgLimpia},
        {QString::fromLatin1(kSlug), slugLimpio},
    };
    for (const auto& [clave, valor] : valores) {
        if (!config.guardar(clave, valor, &detalle)) {
            asignarEstado(QStringLiteral("error"), detalle);
            return;
        }
    }

    refrescarConfiguracion();
    if (!llaveroDisponible_) {
        estado_ = QStringLiteral("sin_llavero");
    } else if (!configurado()) {
        estado_ = QStringLiteral("sin_configurar");
    } else if (estado_ == QLatin1String("sin_configurar")
               || estado_ == QLatin1String("sin_llavero")
               || estado_ == QLatin1String("error")) {
        estado_ = QStringLiteral("pendiente");
    }
    error_.clear();
    emit configuracionCambiada();
    emit estadoCambiado();
}

void SyncController::guardarToken(const QString& token)
{
    if (!requiereEdicion()) {
        return;
    }
    const QString limpio = token.trimmed();
    if (limpio.isEmpty() || limpio.contains(QRegularExpression(QStringLiteral("\\s")))) {
        asignarEstado(estado_,
                      QStringLiteral("El token no puede estar vacío ni contener espacios."));
        return;
    }
    if (!llaveroDisponible_) {
        asignarEstado(QStringLiteral("sin_llavero"),
                      QStringLiteral("El llavero del sistema no está disponible; no se guarda el "
                                     "token en disco."));
        return;
    }
    const QString uuid = clinicaUuid();
    if (uuid.isEmpty()) {
        asignarEstado(estado_, QStringLiteral(
            "Aún no hay una clínica instalada; completa el registro antes de guardar el token."));
        return;
    }

    // El token de grupo de Turso abre la base de la clínica y el buzón; se
    // guarda en ambas claves para que una rotación futura pueda separarlos.
    QString detalle;
    const bool okClinica =
        secretos_.guardar(fuzzy::core::claves::tokenClinica(uuid), limpio, &detalle);
    const bool okBuzon = okClinica
        && secretos_.guardar(fuzzy::core::claves::tokenBuzon(uuid), limpio, &detalle);
    if (!okClinica || !okBuzon) {
        if (okClinica) {
            QString ignorado;
            secretos_.borrar(fuzzy::core::claves::tokenClinica(uuid), &ignorado);
        }
        asignarEstado(QStringLiteral("sin_llavero"), detalle);
        return;
    }

    refrescarConfiguracion();
    estado_ = configurado() ? QStringLiteral("pendiente") : QStringLiteral("sin_configurar");
    error_.clear();
    emit configuracionCambiada();
    emit estadoCambiado();
}

void SyncController::borrarToken()
{
    if (!requiereEdicion()) {
        return;
    }
    const QString uuid = clinicaUuid();
    if (uuid.isEmpty()) {
        return;
    }
    QString detalle;
    if (!secretos_.borrar(fuzzy::core::claves::tokenClinica(uuid), &detalle)
        || !secretos_.borrar(fuzzy::core::claves::tokenBuzon(uuid), &detalle)) {
        asignarEstado(QStringLiteral("sin_llavero"), detalle);
        return;
    }
    refrescarConfiguracion();
    estado_ = QStringLiteral("sin_configurar");
    error_.clear();
    emit configuracionCambiada();
    emit estadoCambiado();
}

std::unique_ptr<IQueryExecutor> SyncController::crearEjecutor(const QString& url,
                                                              const QString& token)
{
    return fabrica_(url, token, org_);
}

void SyncController::sondearRemoto(IQueryExecutor& ejecutor, bool& ok, QString& estado,
                                   QString& error) const
{
    const ExecResult resultado = ejecutor.execute(QStringLiteral("SELECT 1"));
    if (resultado.ok) {
        ok = true;
        return;
    }
    ok = false;
    if (const auto* turso = dynamic_cast<const TursoHttpExecutor*>(&ejecutor)) {
        if (turso->accesoDenegado()) {
            estado = QStringLiteral("sin_acceso");
            error = QStringLiteral("El servidor rechazó el token (%1).").arg(turso->ultimoError());
            return;
        }
        if (!turso->ultimoError().isEmpty()) {
            error = QStringLiteral("No se pudo contactar el servidor: %1").arg(turso->ultimoError());
        }
    }
    estado = QStringLiteral("sin_red");
    if (error.isEmpty()) {
        error = QStringLiteral("No se pudo contactar el servidor remoto.");
    }
}

void SyncController::probarConexion()
{
    if (sincronizando_) {
        return;
    }

    pruebaOk_ = false;
    pruebaResultado_.clear();

    if (!llaveroDisponible_) {
        pruebaResultado_ = QStringLiteral("El llavero del sistema no está disponible.");
        emit pruebaCambiada();
        return;
    }
    const QString uuid = clinicaUuid();
    if (uuid.isEmpty()) {
        pruebaResultado_ = QStringLiteral("No hay una clínica instalada en este nodo.");
        emit pruebaCambiada();
        return;
    }
    QString errorLectura;
    const QString token = secretos_.leer(fuzzy::core::claves::tokenClinica(uuid), &errorLectura);
    if (!errorLectura.isEmpty()) {
        pruebaResultado_ = QStringLiteral("No se pudo leer el token del llavero: %1").arg(errorLectura);
        emit pruebaCambiada();
        return;
    }
    if (clinicUrl_.isEmpty() || inboxUrl_.isEmpty()) {
        pruebaResultado_ = QStringLiteral("Faltan las URL de la clínica o del buzón.");
        emit pruebaCambiada();
        return;
    }
    if (token.isEmpty()) {
        pruebaResultado_ = QStringLiteral("Falta el token del nodo.");
        emit pruebaCambiada();
        return;
    }
    QString tokenBuzon = secretos_.leer(fuzzy::core::claves::tokenBuzon(uuid));
    if (tokenBuzon.isEmpty()) {
        tokenBuzon = token;
    }

    auto clinicaRemota = crearEjecutor(clinicUrl_, token);
    auto buzonRemoto = crearEjecutor(inboxUrl_, tokenBuzon);
    if (!clinicaRemota || !buzonRemoto) {
        pruebaResultado_ = QStringLiteral("No se pudo preparar la conexión remota.");
        emit pruebaCambiada();
        return;
    }

    bool ok = true;
    QString estado;
    QString detalle;
    sondearRemoto(*clinicaRemota, ok, estado, detalle);
    if (ok) {
        sondearRemoto(*buzonRemoto, ok, estado, detalle);
    }
    pruebaOk_ = ok;
    pruebaResultado_ = ok ? QStringLiteral("La base de la clínica y el buzón responden.")
                          : detalle;
    emit pruebaCambiada();
}

void SyncController::sincronizarAhora()
{
    if (sincronizando_) {
        return;
    }
    if (!llaveroDisponible_) {
        asignarEstado(QStringLiteral("sin_llavero"),
                      QStringLiteral("El llavero del sistema no está disponible; el token del nodo "
                                     "no se puede leer."));
        return;
    }
    const QString uuid = clinicaUuid();
    if (uuid.isEmpty()) {
        asignarEstado(QStringLiteral("error"),
                      QStringLiteral("No hay una clínica instalada en este nodo."));
        return;
    }

    QString errorLectura;
    const QString token = secretos_.leer(fuzzy::core::claves::tokenClinica(uuid), &errorLectura);
    if (!errorLectura.isEmpty()) {
        asignarEstado(QStringLiteral("sin_llavero"), errorLectura);
        return;
    }
    if (clinicUrl_.isEmpty() || inboxUrl_.isEmpty() || token.isEmpty()) {
        QString motivo = QStringLiteral("Faltan las URL de la clínica y del buzón.");
        if (!clinicUrl_.isEmpty() && !inboxUrl_.isEmpty()) {
            motivo = QStringLiteral("Falta el token del nodo; introdúcelo en Ajustes → "
                                    "Sincronización.");
        }
        asignarEstado(QStringLiteral("sin_configurar"), motivo);
        return;
    }

    QString tokenBuzon = secretos_.leer(fuzzy::core::claves::tokenBuzon(uuid));
    if (tokenBuzon.isEmpty()) {
        tokenBuzon = token;
    }

    sincronizando_ = true;
    estado_ = QStringLiteral("sincronizando");
    error_.clear();
    emit estadoCambiado();

    auto clinicaRemota = crearEjecutor(clinicUrl_, token);
    auto buzonRemoto = crearEjecutor(inboxUrl_, tokenBuzon);
    if (!clinicaRemota || !buzonRemoto) {
        asignarEstado(QStringLiteral("error"),
                      QStringLiteral("No se pudo preparar la conexión remota."));
        return;
    }

    bool ok = true;
    QString estadoFallo;
    QString detalleFallo;
    sondearRemoto(*clinicaRemota, ok, estadoFallo, detalleFallo);
    if (!ok) {
        asignarEstado(estadoFallo, detalleFallo);
        return;
    }
    sondearRemoto(*buzonRemoto, ok, estadoFallo, detalleFallo);
    if (!ok) {
        asignarEstado(estadoFallo,
                      QStringLiteral("Buzón: %1").arg(detalleFallo));
        return;
    }

    // Identidad estable del nodo: si `sync_meta` ya la tiene se conserva; si
    // no, se genera una y `SyncEngine::preparar` la persiste.
    QString nodo;
    {
        const auto filas = local_.query(
            QStringLiteral("SELECT nodo_uuid FROM sync_meta WHERE id = 1"));
        if (!filas.empty() && !filas.front().values.empty()) {
            nodo = filas.front().values.front().toString();
        }
    }
    if (nodo.isEmpty()) {
        nodo = fuzzy::core::uuidNuevo();
    }

    SyncEngine motor(local_, *clinicaRemota, nodo);
    const fuzzy::core::ResultadoSync sync = motor.sincronizar();
    if (!sync.ok) {
        QString estado = QStringLiteral("sin_red");
        if (const auto* turso = dynamic_cast<const TursoHttpExecutor*>(clinicaRemota.get())) {
            if (turso->accesoDenegado()) {
                estado = QStringLiteral("sin_acceso");
            }
        }
        QString detalle = sync.error;
        if (detalle.isEmpty()) {
            detalle = QStringLiteral("La sincronización no pudo completarse.");
        }
        asignarEstado(estado, detalle);
        return;
    }

    fuzzy::core::BuzonService buzon(*buzonRemoto, &local_);
    const fuzzy::core::ResultadoRecoleccion recoleccion = buzon.recolectar(uuid);
    if (!recoleccion.ok) {
        QString estado = QStringLiteral("sin_red");
        if (const auto* turso = dynamic_cast<const TursoHttpExecutor*>(buzonRemoto.get())) {
            if (turso->accesoDenegado()) {
                estado = QStringLiteral("sin_acceso");
            }
        }
        QString detalle = recoleccion.errores.join(QStringLiteral(" | "));
        if (detalle.isEmpty()) {
            detalle = QStringLiteral("El buzón no pudo recolectarse.");
        }
        asignarEstado(estado, QStringLiteral("Buzón: %1").arg(detalle));
        return;
    }

    altasRecolectadas_ = recoleccion.procesadas;
    ultimaSyncMs_ = QDateTime::currentMSecsSinceEpoch();
    ConfiguracionStore(local_).guardar(QString::fromLatin1(kUltimaSync),
                                       QString::number(ultimaSyncMs_));

    // Fase 2: después del buzón, para que lo recién recolectado también se
    // proyecte, se migra/proyecta cada portal activo y se procesan sus
    // solicitudes de cita. Un portal que falla no bloquea a los demás: su
    // error queda en la lista y se reintenta en la siguiente pasada.
    const QList<ResultadoPortal> resultadosPortales = procesarPortalesActivos(ultimaSyncMs_);
    solicitudesProcesadas_ = 0;
    int erroresPortales = 0;
    QStringList detallesPortales;
    for (const ResultadoPortal& resultado : resultadosPortales) {
        solicitudesProcesadas_ += resultado.procesadas;
        if (!resultado.ok) {
            ++erroresPortales;
            detallesPortales.append(resultado.error);
        }
    }

    if (erroresPortales > 0) {
        asignarEstado(QStringLiteral("parcial"),
                      QStringLiteral("Portales (%1): %2")
                          .arg(erroresPortales)
                          .arg(detallesPortales.join(QStringLiteral(" | "))));
    } else {
        asignarEstado(QStringLiteral("sincronizado"), QString());
    }
    emit sincronizado(altasRecolectadas_);
}

SyncController::ResultadoPortal SyncController::procesarPortal(const QString& portal_uuid,
                                                               qint64 ahora)
{
    ResultadoPortal resultado;
    resultado.portal_uuid = portal_uuid;

    if (bases_ == nullptr) {
        resultado.error = QStringLiteral("no hay almacén de portales configurado");
        return resultado;
    }

    // 1. Migración perezosa del esquema del portal.
    fuzzy::core::PortalTokenService tokens(local_, bases_);
    fuzzy::core::PortalProvisioner provisioner(local_, tokens, *bases_);
    if (!provisioner.migrar(portal_uuid)) {
        resultado.error = QStringLiteral("no se pudo migrar la base del portal");
        return resultado;
    }

    // 2. Proyección idempotente de los datos de la ficha.
    fuzzy::core::PortalProjector proyector(local_, *bases_);
    const fuzzy::core::ResultadoProyeccion proyeccion = proyector.proyectar(portal_uuid);
    if (!proyeccion.ok) {
        resultado.error = QStringLiteral("proyección: %1").arg(proyeccion.error);
        return resultado;
    }
    resultado.filas = proyeccion.filas;

    // 3. Ida y vuelta de solicitudes de cita.
    fuzzy::core::SolicitudCitaService solicitudes(local_, *bases_);
    const fuzzy::core::ResultadoSolicitudes procesadas =
        solicitudes.procesar(portal_uuid, ahora);
    if (!procesadas.ok) {
        resultado.error = QStringLiteral("solicitudes: %1").arg(procesadas.error);
        return resultado;
    }
    resultado.procesadas = procesadas.procesadas.size();
    resultado.ok = true;
    return resultado;
}

QList<SyncController::ResultadoPortal> SyncController::procesarPortalesActivos(qint64 ahora)
{
    QList<ResultadoPortal> resultados;
    if (bases_ == nullptr) {
        return resultados;
    }

    const auto filas = local_.query(QStringLiteral(
        "SELECT uuid FROM portales WHERE estado = 'activo' AND deleted_at IS NULL "
        "ORDER BY id"));
    for (const auto& fila : filas) {
        if (fila.values.empty()) {
            continue;
        }
        const QString portal_uuid = fila.values.front().toString();
        ResultadoPortal resultado = procesarPortal(portal_uuid, ahora);
        if (resultado.ok) {
            local_.execute(QStringLiteral(
                               "UPDATE portales SET ultima_sync_at = ?, updated_at = ? "
                               "WHERE uuid = ? AND deleted_at IS NULL"),
                           {QVariant::fromValue(ahora), QVariant::fromValue(ahora),
                            QVariant(portal_uuid)});
            errorPortales_.remove(portal_uuid);
        } else {
            errorPortales_.insert(portal_uuid, resultado.error);
        }
        filasPortales_.insert(portal_uuid, resultado.filas);
        procesadasPortales_.insert(portal_uuid, resultado.procesadas);
        resultados.append(resultado);
    }
    return resultados;
}

void SyncController::proyectarAhora(const QString& portalUuid)
{
    if (sincronizando_) {
        return;
    }
    if (bases_ == nullptr) {
        asignarEstado(estado_, QStringLiteral("No hay almacén de portales configurado."));
        return;
    }
    if (portalUuid.isEmpty()) {
        asignarEstado(estado_, QStringLiteral("Falta el portal que se quiere proyectar."));
        return;
    }

    const auto fila = local_.query(
        QStringLiteral("SELECT estado FROM portales WHERE uuid = ? AND deleted_at IS NULL"),
        {QVariant(portalUuid)});
    if (fila.size() != 1 || fila.front().values.empty()) {
        asignarEstado(estado_, QStringLiteral("El portal no existe."));
        return;
    }
    if (fila.front().values.front().toString() != QLatin1String("activo")) {
        asignarEstado(estado_, QStringLiteral("El portal no está activo."));
        return;
    }

    const QString estadoPrevio = estado_;
    sincronizando_ = true;
    estado_ = QStringLiteral("sincronizando");
    error_.clear();
    emit estadoCambiado();

    const qint64 ahora = QDateTime::currentMSecsSinceEpoch();
    const ResultadoPortal resultado = procesarPortal(portalUuid, ahora);
    solicitudesProcesadas_ = resultado.procesadas;
    filasPortales_.insert(portalUuid, resultado.filas);
    procesadasPortales_.insert(portalUuid, resultado.procesadas);
    if (resultado.ok) {
        local_.execute(QStringLiteral(
                           "UPDATE portales SET ultima_sync_at = ?, updated_at = ? "
                           "WHERE uuid = ? AND deleted_at IS NULL"),
                       {QVariant::fromValue(ahora), QVariant::fromValue(ahora),
                        QVariant(portalUuid)});
        errorPortales_.remove(portalUuid);
        // Una proyección manual no equivale a una sincronización completa: se
        // conserva el estado previo salvo que se resuelva el último aviso.
        QString estadoFinal = estadoPrevio;
        if (estadoFinal == QLatin1String("parcial") && errorPortales_.isEmpty()) {
            estadoFinal = configurado() ? QStringLiteral("sincronizado")
                                        : QStringLiteral("pendiente");
        }
        asignarEstado(estadoFinal, QString());
    } else {
        errorPortales_.insert(portalUuid, resultado.error);
        asignarEstado(QStringLiteral("parcial"),
                      QStringLiteral("Portal: %1").arg(resultado.error));
    }
    if (resultado.procesadas > 0) {
        emit sincronizado(0);
    }
}

void SyncController::revocarPortal(const QString& portalUuid)
{
    if (!requiereEdicion()) {
        return;
    }
    if (portalUuid.isEmpty()) {
        asignarEstado(estado_, QStringLiteral("Falta el portal que se quiere revocar."));
        return;
    }

    const qint64 ahora = QDateTime::currentMSecsSinceEpoch();
    const fuzzy::core::ExecResult cambio = local_.execute(
        QStringLiteral("UPDATE portales SET estado = 'revocado', updated_at = ? "
                       "WHERE uuid = ? AND estado = 'activo' AND deleted_at IS NULL"),
        {QVariant::fromValue(ahora), QVariant(portalUuid)});
    if (!cambio.ok || cambio.affected != 1) {
        asignarEstado(estado_, QStringLiteral("El portal no existe o ya está revocado."));
        return;
    }

    // El token del nodo para ese portal deja de servir: se borra del llavero.
    if (llaveroDisponible_) {
        QString detalle;
        secretos_.borrar(fuzzy::core::claves::tokenNodoPortal(portalUuid), &detalle);
    }
    errorPortales_.remove(portalUuid);
    QString estadoFinal = estado_;
    if (estadoFinal == QLatin1String("parcial") && errorPortales_.isEmpty()) {
        estadoFinal = configurado() ? QStringLiteral("sincronizado") : QStringLiteral("pendiente");
    }
    asignarEstado(estadoFinal, QString());
}

} // namespace fuzzy::desktop

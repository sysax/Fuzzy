#include "fuzzy/core/MigrationRunner.h"
#include "fuzzy/core/PortalBaseStore.h"
#include "fuzzy/core/PortalProjector.h"
#include "fuzzy/core/PortalProvisioner.h"
#include "fuzzy/core/PortalTokenService.h"
#include "fuzzy/core/SecretStore.h"
#include "fuzzy/core/SqliteExecutor.h"
#include "sync/SyncController.h"

#include <QDate>
#include <QDateTime>
#include <QFile>
#include <QSignalSpy>
#include <QSqlDatabase>
#include <QTemporaryDir>
#include <QtTest>

#include <memory>

using fuzzy::core::IQueryExecutor;
using fuzzy::core::ExecResult;
using fuzzy::core::LocalPortalBaseStore;
using fuzzy::core::MigrationRunner;
using fuzzy::core::PortalBaseStore;
using fuzzy::core::PortalProjector;
using fuzzy::core::PortalProvisioner;
using fuzzy::core::PortalTokenService;
using fuzzy::core::QueryRow;
using fuzzy::core::SecretStore;
using fuzzy::core::SqliteExecutor;
using fuzzy::desktop::SyncController;

namespace {

const QString kClinica = QStringLiteral("aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaa1");
const QString kClienteA = QStringLiteral("11111111-1111-4111-8111-111111111111");
const QString kClienteB = QStringLiteral("22222222-2222-4222-8222-222222222222");
const QString kAlta = QStringLiteral("33333333-3333-4333-8333-333333333333");
const QString kCuenta = QStringLiteral("dddddddd-dddd-4ddd-8ddd-ddddddddddd1");
const QString kCuentaB = QStringLiteral("dddddddd-dddd-4ddd-8ddd-ddddddddddd2");
const QString kMascota = QStringLiteral("eeeeeeee-eeee-4eee-8eee-eeeeeeeeeee1");
const QString kMascotaB = QStringLiteral("eeeeeeee-eeee-4eee-8eee-eeeeeeeeeee2");
const QString kSolicitud = QStringLiteral("f0000000-0000-4000-8000-000000000001");
const QString kSolicitudB = QStringLiteral("f0000000-0000-4000-8000-000000000002");

qint64 contar(IQueryExecutor& db, const QString& tabla)
{
    const auto filas = db.query(QStringLiteral("SELECT count(*) FROM %1").arg(tabla));
    if (filas.empty() || filas.front().values.empty()) {
        return -1;
    }
    return filas.front().values.front().toLongLong();
}

bool aplicarClinic(IQueryExecutor& db)
{
    const MigrationRunner runner = MigrationRunner::clinic();
    return runner.valido() && runner.aplicar(db);
}

bool aplicarInbox(IQueryExecutor& db)
{
    const MigrationRunner runner(QStringLiteral(FUZZY_MIGRATIONS_DIR "/inbox"));
    return runner.valido() && runner.aplicar(db);
}

void sembrarClinica(IQueryExecutor& db, const QString& uuid)
{
    QVERIFY(aplicarClinic(db));
    QVERIFY(db
                .execute(QStringLiteral("INSERT INTO clinicas "
                                        "(uuid, nombre, zona_horaria, created_at, updated_at, "
                                        " activa, sync_state) "
                                        "VALUES (?, 'Clínica Nodo', 'America/Bogota', 1, 1, 1, "
                                        "        'sincronizado')"),
                         {QVariant(uuid)})
                .ok);
}

QString sembrarCliente(IQueryExecutor& db, const QString& uuid, const QString& nombre)
{
    const ExecResult resultado = db.execute(
        QStringLiteral("INSERT INTO clientes "
                       "(uuid, nombre_completo, telefono, correo, activo, created_at, "
                       " updated_at, sync_state) "
                       "VALUES (?, ?, '3001111111', ?, 1, 1000, 1000, 'pendiente')"),
        {QVariant(uuid), QVariant(nombre),
         QVariant(QStringLiteral("cliente-%1@example.com").arg(uuid.left(8)))});
    if (!resultado.ok) {
        return {};
    }
    return uuid;
}

void sembrarAlta(IQueryExecutor& buzon, const QString& uuid, const QString& clinica_uuid)
{
    QVERIFY(buzon
                .execute(QStringLiteral("INSERT INTO altas "
                                        "(uuid, clinica_uuid, nombre, correo, telefono, mascota, "
                                        " motivo, franja, creada_at) "
                                        "VALUES (?, ?, 'Ana Uno', 'ana@example.com', "
                                        "        '3001234567', 'Luna', 'Control', '09:30', "
                                        "        1700000000000)"),
                         {QVariant(uuid), QVariant(clinica_uuid)})
                .ok);
}

QString nombreCliente(IQueryExecutor& db, const QString& uuid)
{
    const auto filas = db.query(
        QStringLiteral("SELECT nombre_completo FROM clientes WHERE uuid = ?"), {QVariant(uuid)});
    return filas.empty() ? QString() : filas.front().values.front().toString();
}

qint64 idDe(IQueryExecutor& db, const QString& tabla, const QString& uuid)
{
    const auto filas = db.query(
        QStringLiteral("SELECT id FROM %1 WHERE uuid = ?").arg(tabla), {QVariant(uuid)});
    if (filas.empty() || filas.front().values.empty()) {
        return 0;
    }
    return filas.front().values.front().toLongLong();
}

struct CuentaPrueba
{
    qint64 cliente_id = 0;
    qint64 cuenta_id = 0;
    QString mascota_uuid;
};

CuentaPrueba sembrarCuentaConMascota(IQueryExecutor& db, const QString& cliente_uuid,
                                     const QString& cuenta_uuid, const QString& mascota_uuid,
                                     const QString& correo)
{
    CuentaPrueba datos;
    datos.cliente_id = idDe(db, QStringLiteral("clientes"), cliente_uuid);
    if (datos.cliente_id <= 0) {
        return datos;
    }
    const ExecResult cuenta = db.execute(
        QStringLiteral("INSERT INTO cuentas "
                       "(uuid, cliente_id, correo, password_hash, estado, activo, "
                       " created_at, updated_at, sync_state) "
                       "VALUES (?, ?, ?, 'hash', 'Activa', 1, 1, 1, 'pendiente')"),
        {QVariant(cuenta_uuid), QVariant::fromValue(datos.cliente_id), QVariant(correo)});
    if (!cuenta.ok) {
        return datos;
    }
    datos.cuenta_id = cuenta.last_insert_id.toLongLong();
    const ExecResult mascota = db.execute(
        QStringLiteral("INSERT INTO mascotas "
                       "(uuid, cliente_id, nombre, especie, sexo, peso_kg, activo, castrado, "
                       " created_at, updated_at, sync_state) "
                       "VALUES (?, ?, 'Luna', 'Perro', 'Hembra', 12, 1, 0, 1, 1, 'pendiente')"),
        {QVariant(mascota_uuid), QVariant::fromValue(datos.cliente_id)});
    if (!mascota.ok) {
        return {};
    }
    datos.mascota_uuid = mascota_uuid;
    return datos;
}

QString crearPortal(IQueryExecutor& clinica, PortalBaseStore& bases, const CuentaPrueba& datos,
                    const QString& token)
{
    PortalTokenService tokens(clinica, &bases);
    PortalProvisioner provisioner(clinica, tokens, bases);
    const auto creado =
        provisioner.crear(kClinica, datos.cuenta_id, datos.cliente_id, QString(), token);
    if (!creado.has_value()) {
        return {};
    }
    PortalProjector proyector(clinica, bases);
    if (!proyector.proyectar(creado->portal_uuid).ok) {
        return {};
    }
    return creado->portal_uuid;
}

bool insertarSolicitudPortal(PortalBaseStore& bases, const QString& portal_uuid,
                             const QString& solicitud_uuid, const QString& mascota_uuid,
                             const QDate& dia, const QString& hora)
{
    auto portal = bases.abrir(portal_uuid);
    if (!portal) {
        return false;
    }
    return portal->execute(
                     QStringLiteral("INSERT INTO solicitudes_cita "
                                    "(uuid, mascota_uuid, tipo_servicio, fecha_preferida, "
                                    " hora_preferida, motivo, estado, created_at, updated_at) "
                                    "VALUES (?, ?, 'Médica', ?, ?, 'Control', 'Pendiente', "
                                    "1, 1)"),
                     {QVariant(solicitud_uuid), QVariant(mascota_uuid),
                      QVariant(dia.toString(QStringLiteral("yyyy-MM-dd"))), QVariant(hora)})
        .ok;
}

QVariantMap portalEnLista(const SyncController& sync, const QString& portal_uuid)
{
    const QVariantList portales = sync.portales();
    for (const QVariant& valor : portales) {
        const QVariantMap item = valor.toMap();
        if (item.value(QStringLiteral("uuid")).toString() == portal_uuid) {
            return item;
        }
    }
    return {};
}

// Falla al abrir un portal concreto mientras `caido` está activo; el resto
// delega en el almacén real. Permite simular un portal inalcanzable sin
// destruir su base.
class StoreIntermitente final : public PortalBaseStore
{
public:
    StoreIntermitente(PortalBaseStore& real, QString portal_fallido, bool* caido)
        : real_(real), portal_fallido_(std::move(portal_fallido)), caido_(caido)
    {
    }

    bool crear(const QString& portal_uuid) override { return real_.crear(portal_uuid); }
    bool eliminar(const QString& portal_uuid) override { return real_.eliminar(portal_uuid); }
    bool existe(const QString& portal_uuid) const override
    {
        if (*caido_ && portal_uuid == portal_fallido_) {
            return false;
        }
        return real_.existe(portal_uuid);
    }

    std::unique_ptr<IQueryExecutor> abrir(const QString& portal_uuid) override
    {
        if (*caido_ && portal_uuid == portal_fallido_) {
            return nullptr;
        }
        return real_.abrir(portal_uuid);
    }

private:
    PortalBaseStore& real_;
    QString portal_fallido_;
    bool* caido_;
};

class SecretosSinLlavero final : public SecretStore
{
public:
    QString nombreBackend() const override { return QStringLiteral("ninguno"); }
    bool disponible() const override { return false; }

    QString leer(const QString&, QString* error) override
    {
        if (error != nullptr) {
            *error = QStringLiteral("no hay llavero");
        }
        return {};
    }

    bool guardar(const QString&, const QString&, QString* error) override
    {
        if (error != nullptr) {
            *error = QStringLiteral("no hay llavero");
        }
        return false;
    }

    bool borrar(const QString&, QString* error) override
    {
        if (error != nullptr) {
            *error = QStringLiteral("no hay llavero");
        }
        return false;
    }
};

// Simula un Turso inalcanzable y permite "recuperar la red" a mitad del test.
class EjecutorInestable final : public IQueryExecutor
{
public:
    EjecutorInestable(bool* caido, IQueryExecutor& remoto)
        : caido_(caido), remoto_(remoto) {}

    ExecResult execute(const QString& sql, const std::vector<QVariant>& params) override
    {
        if (*caido_) {
            return {};
        }
        return remoto_.execute(sql, params);
    }

    std::vector<QueryRow> query(const QString& sql, const std::vector<QVariant>& params) override
    {
        if (*caido_) {
            return {};
        }
        return remoto_.query(sql, params);
    }

private:
    bool* caido_;
    IQueryExecutor& remoto_;
};

class EjecutorConGancho final : public IQueryExecutor
{
public:
    EjecutorConGancho(IQueryExecutor& remoto, std::function<void()> gancho)
        : remoto_(remoto), gancho_(std::move(gancho)) {}

    ExecResult execute(const QString& sql, const std::vector<QVariant>& params) override
    {
        disparar();
        return remoto_.execute(sql, params);
    }

    std::vector<QueryRow> query(const QString& sql, const std::vector<QVariant>& params) override
    {
        disparar();
        return remoto_.query(sql, params);
    }

private:
    void disparar()
    {
        if (!disparado_) {
            disparado_ = true;
            if (gancho_) {
                gancho_();
            }
        }
    }

    IQueryExecutor& remoto_;
    std::function<void()> gancho_;
    bool disparado_ = false;
};

} // namespace

class TstSyncController : public QObject
{
    Q_OBJECT

private slots:
    void sinConfiguracionYMetodos();
    void soloAdminEditaYValidaUrls();
    void sinLlaveroFallaCerrado();
    void sincronizaEntreDosNodosYRecolectaBuzon();
    void errorDeRedYReintento();
    void probarConexionYSinSolapamiento();
    void proyectaPortalesYProcesaSolicitudes();
    void falloParcialDePortalYReintento();
    void proyectarAhoraYRevocarPortal();
};

void TstSyncController::sinConfiguracionYMetodos()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    SqliteExecutor local(QStringLiteral("sync_sin_config"), dir.filePath(QStringLiteral("local.db")));
    sembrarClinica(local, kClinica);
    const auto secretos = fuzzy::core::crearSecretStoreEnMemoria();

    SyncController sync(local, *secretos);
    QCOMPARE(sync.estado(), QStringLiteral("sin_configurar"));
    QVERIFY(!sync.configurado());
    QVERIFY(!sync.puedeEditar());
    QCOMPARE(sync.pendientes(), 0);
    QCOMPARE(sync.ultimaSync(), QStringLiteral("Nunca"));

    // El temporizador se puede programar sin esperar 60 s en el test.
    sync.setIntervaloMs(10);
    sync.setPuedeEditar(false);
    QVERIFY(!sync.puedeEditar());
}

void TstSyncController::soloAdminEditaYValidaUrls()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString ruta = dir.filePath(QStringLiteral("local.db"));
    SqliteExecutor local(QStringLiteral("sync_validacion"), ruta);
    sembrarClinica(local, kClinica);
    const auto secretos = fuzzy::core::crearSecretStoreEnMemoria();

    SyncController sync(local, *secretos);
    sync.setPuedeEditar(false);
    sync.guardarConfiguracion(QStringLiteral("https://clinica.test"),
                              QStringLiteral("https://buzon.test"), QStringLiteral("org"),
                              QStringLiteral("aurora"));
    QVERIFY(sync.error().contains(QStringLiteral("administrador")));
    QCOMPARE(sync.clinicUrl(), QString());

    sync.setPuedeEditar(true);
    QCOMPARE(SyncController::normalizarUrl(QStringLiteral("turso://clinica.test")),
             QStringLiteral("libsql://clinica.test"));
    QCOMPARE(SyncController::normalizarUrl(QStringLiteral("libsql://clinica.test/")),
             QStringLiteral("libsql://clinica.test"));
    QCOMPARE(SyncController::normalizarUrl(QStringLiteral("https://clinica.test")),
             QStringLiteral("libsql://clinica.test"));
    QVERIFY(SyncController::normalizarUrl(QStringLiteral("libsql://clinica.test?authToken=x"))
                .isEmpty());
    QVERIFY(SyncController::normalizarUrl(QStringLiteral("http://clinica.test")).isEmpty());
    QVERIFY(SyncController::normalizarUrl(QStringLiteral("clinica.test")).isEmpty());

    sync.guardarConfiguracion(QStringLiteral("https://clinica.test"),
                              QStringLiteral("https://buzon.test"), QStringLiteral("etnniasoft"),
                              QStringLiteral("aurora"));
    QVERIFY2(sync.error().isEmpty(), qPrintable(sync.error()));
    QCOMPARE(sync.clinicUrl(), QStringLiteral("libsql://clinica.test"));
    QCOMPARE(sync.inboxUrl(), QStringLiteral("libsql://buzon.test"));
    QCOMPARE(sync.org(), QStringLiteral("etnniasoft"));
    QCOMPARE(sync.slug(), QStringLiteral("aurora"));
    QVERIFY(!sync.configurado()); // falta el token

    sync.guardarToken(QStringLiteral("token-de-prueba-123"));
    QVERIFY2(sync.error().isEmpty(), qPrintable(sync.error()));
    QVERIFY(sync.configurado());
    QVERIFY(sync.tokenConfigurado());
    QCOMPARE(sync.estado(), QStringLiteral("pendiente"));

    // El token no queda en la base local.
    QFile archivo(ruta);
    QVERIFY(archivo.open(QIODevice::ReadOnly));
    QVERIFY(!archivo.readAll().contains("token-de-prueba-123"));

    sync.borrarToken();
    QVERIFY(!sync.tokenConfigurado());
    QCOMPARE(sync.estado(), QStringLiteral("sin_configurar"));
}

void TstSyncController::sinLlaveroFallaCerrado()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    SqliteExecutor local(QStringLiteral("sync_sin_llavero"),
                         dir.filePath(QStringLiteral("local.db")));
    sembrarClinica(local, kClinica);
    SecretosSinLlavero secretos;

    SyncController sync(local, secretos);
    QVERIFY(!sync.llaveroDisponible());
    QCOMPARE(sync.estado(), QStringLiteral("sin_llavero"));
    QVERIFY(!sync.error().isEmpty());

    sync.setPuedeEditar(true);
    sync.guardarToken(QStringLiteral("token-de-prueba"));
    QVERIFY(!sync.tokenConfigurado());
    QCOMPARE(sync.estado(), QStringLiteral("sin_llavero"));

    sync.probarConexion();
    QVERIFY(!sync.pruebaOk());
    QVERIFY(sync.pruebaResultado().contains(QStringLiteral("llavero")));

    sync.sincronizarAhora();
    QCOMPARE(sync.estado(), QStringLiteral("sin_llavero"));
}

void TstSyncController::sincronizaEntreDosNodosYRecolectaBuzon()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString rutaRemotaClinica = dir.filePath(QStringLiteral("remota-clinica.db"));
    const QString rutaRemotaBuzon = dir.filePath(QStringLiteral("remota-buzon.db"));

    {
        SqliteExecutor remota(QStringLiteral("sync_remota_clinica"),
                              rutaRemotaClinica);
        QVERIFY(aplicarClinic(remota));
    }
    {
        SqliteExecutor buzon(QStringLiteral("sync_remota_buzon"), rutaRemotaBuzon);
        QVERIFY(aplicarInbox(buzon));
    }

    SqliteExecutor nodoA(QStringLiteral("sync_nodo_a"), dir.filePath(QStringLiteral("a.db")));
    SqliteExecutor nodoB(QStringLiteral("sync_nodo_b"), dir.filePath(QStringLiteral("b.db")));
    sembrarClinica(nodoA, kClinica);
    sembrarClinica(nodoB, kClinica);
    sembrarCliente(nodoA, kClienteA, QStringLiteral("Cliente Nodo A"));
    sembrarCliente(nodoB, kClienteB, QStringLiteral("Cliente Nodo B"));

    const auto secretosA = fuzzy::core::crearSecretStoreEnMemoria();
    const auto secretosB = fuzzy::core::crearSecretStoreEnMemoria();
    int conexiones = 0;
    SyncController::FabricaEjecutor fabrica =
        [&](const QString& url, const QString&, const QString&) -> std::unique_ptr<IQueryExecutor> {
        const QString nombre = QStringLiteral("sync_remoto_%1").arg(++conexiones);
        if (url == QLatin1String("libsql://clinica.test")) {
            return std::make_unique<SqliteExecutor>(nombre, rutaRemotaClinica);
        }
        return std::make_unique<SqliteExecutor>(nombre, rutaRemotaBuzon);
    };

    SyncController syncA(nodoA, *secretosA, nullptr, fabrica);
    SyncController syncB(nodoB, *secretosB, nullptr, fabrica);
    for (SyncController* sync : {&syncA, &syncB}) {
        sync->setPuedeEditar(true);
        sync->guardarConfiguracion(QStringLiteral("https://clinica.test"),
                                   QStringLiteral("https://buzon.test"),
                                   QStringLiteral("etnniasoft"), QStringLiteral("aurora"));
        sync->guardarToken(QStringLiteral("token-del-grupo"));
        QVERIFY2(sync->configurado(), qPrintable(sync->error()));
    }

    QSignalSpy sincronizadoA(&syncA, &SyncController::sincronizado);

    // A empuja su cliente.
    syncA.sincronizarAhora();
    QVERIFY2(syncA.estado() == QLatin1String("sincronizado"), qPrintable(syncA.error()));
    QVERIFY(syncA.error().isEmpty());
    QCOMPARE(syncA.pendientes(), 0);
    QVERIFY(syncA.ultimaSyncMs() > 0);
    QCOMPARE(sincronizadoA.count(), 1);
    QCOMPARE(sincronizadoA.takeFirst().at(0).toInt(), 0);

    {
        SqliteExecutor remota(QStringLiteral("sync_lector_log_1"), rutaRemotaClinica);
        QCOMPARE(contar(remota, QStringLiteral("sync_change_log")), 1LL);
    }
    QCOMPARE(nombreCliente(nodoA, kClienteA), QStringLiteral("Cliente Nodo A"));

    // B empuja el suyo y jala el de A.
    syncB.sincronizarAhora();
    QVERIFY2(syncB.estado() == QLatin1String("sincronizado"), qPrintable(syncB.error()));
    QCOMPARE(contar(nodoB, QStringLiteral("clientes")), 2LL);
    QCOMPARE(nombreCliente(nodoB, kClienteA), QStringLiteral("Cliente Nodo A"));

    // A jala el de B.
    syncA.sincronizarAhora();
    QVERIFY2(syncA.estado() == QLatin1String("sincronizado"), qPrintable(syncA.error()));
    QCOMPARE(contar(nodoA, QStringLiteral("clientes")), 2LL);
    QCOMPARE(nombreCliente(nodoA, kClienteB), QStringLiteral("Cliente Nodo B"));

    // Las identidades de nodo son estables y distintas.
    const auto nodoUuidA = nodoA.query(QStringLiteral("SELECT nodo_uuid FROM sync_meta WHERE id = 1"));
    const auto nodoUuidB = nodoB.query(QStringLiteral("SELECT nodo_uuid FROM sync_meta WHERE id = 1"));
    QVERIFY(!nodoUuidA.empty() && !nodoUuidA.front().values.empty());
    QVERIFY(!nodoUuidB.empty() && !nodoUuidB.front().values.empty());
    QVERIFY(nodoUuidA.front().values.front().toString()
            != nodoUuidB.front().values.front().toString());
    const QString uuidA = nodoUuidA.front().values.front().toString();
    syncA.sincronizarAhora();
    QCOMPARE(nodoA.query(QStringLiteral("SELECT nodo_uuid FROM sync_meta WHERE id = 1"))
                 .front()
                 .values.front()
                 .toString(),
             uuidA);

    // Un alta en el buzón remoto se consume una sola vez.
    {
        SqliteExecutor buzon(QStringLiteral("sync_sembrar_alta"), rutaRemotaBuzon);
        sembrarAlta(buzon, kAlta, kClinica);
    }
    sincronizadoA.clear();
    syncA.sincronizarAhora();
    QVERIFY2(syncA.estado() == QLatin1String("sincronizado"), qPrintable(syncA.error()));
    QCOMPARE(syncA.altasRecolectadas(), 1);
    QCOMPARE(sincronizadoA.count(), 1);
    QCOMPARE(sincronizadoA.takeFirst().at(0).toInt(), 1);
    QCOMPARE(contar(nodoA, QStringLiteral("mascotas")), 1LL);
    QCOMPARE(contar(nodoA, QStringLiteral("citas")), 1LL);

    syncA.sincronizarAhora();
    QVERIFY2(syncA.estado() == QLatin1String("sincronizado"), qPrintable(syncA.error()));
    QCOMPARE(syncA.altasRecolectadas(), 0);
    QCOMPARE(contar(nodoA, QStringLiteral("mascotas")), 1LL);
    QCOMPARE(contar(nodoA, QStringLiteral("citas")), 1LL);
    {
        SqliteExecutor buzon(QStringLiteral("sync_verificar_buzon"), rutaRemotaBuzon);
        QCOMPARE(contar(buzon, QStringLiteral("altas")), 0LL);
    }
}

void TstSyncController::errorDeRedYReintento()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString rutaRemotaClinica = dir.filePath(QStringLiteral("remota-clinica.db"));
    const QString rutaRemotaBuzon = dir.filePath(QStringLiteral("remota-buzon.db"));
    SqliteExecutor local(QStringLiteral("sync_reintento"),
                         dir.filePath(QStringLiteral("local.db")));
    SqliteExecutor remotaClinica(QStringLiteral("sync_reintento_remota"),
                                 rutaRemotaClinica);
    SqliteExecutor remotaBuzon(QStringLiteral("sync_reintento_buzon"), rutaRemotaBuzon);
    sembrarClinica(local, kClinica);
    sembrarCliente(local, kClienteA, QStringLiteral("Cliente Pendiente"));
    QVERIFY(aplicarClinic(remotaClinica));
    QVERIFY(aplicarInbox(remotaBuzon));

    const auto secretos = fuzzy::core::crearSecretStoreEnMemoria();

    bool caido = true;
    SyncController::FabricaEjecutor fabrica =
        [&](const QString& url, const QString&, const QString&) -> std::unique_ptr<IQueryExecutor> {
        IQueryExecutor* real = (url == QLatin1String("libsql://clinica.test"))
                                   ? static_cast<IQueryExecutor*>(&remotaClinica)
                                   : static_cast<IQueryExecutor*>(&remotaBuzon);
        return std::make_unique<EjecutorInestable>(&caido, *real);
    };

    SyncController sync(local, *secretos, nullptr, fabrica);
    sync.setPuedeEditar(true);
    sync.guardarConfiguracion(QStringLiteral("https://clinica.test"),
                              QStringLiteral("https://buzon.test"), QStringLiteral("etnniasoft"),
                              QStringLiteral("aurora"));
    sync.guardarToken(QStringLiteral("token-del-grupo"));

    sync.sincronizarAhora();
    QCOMPARE(sync.estado(), QStringLiteral("sin_red"));
    QVERIFY(!sync.error().isEmpty());
    QVERIFY(!sync.sincronizando());
    // Nada se marcó como enviado: el evento sigue pendiente para el reintento.
    QCOMPARE(sync.pendientes(), 1);

    // El sondeo manual también informa el fallo sin lanzar nada.
    sync.probarConexion();
    QVERIFY(!sync.pruebaOk());
    QVERIFY(!sync.pruebaResultado().isEmpty());

    caido = false;
    sync.sincronizarAhora();
    QVERIFY2(sync.estado() == QLatin1String("sincronizado"), qPrintable(sync.error()));
    QCOMPARE(sync.pendientes(), 0);
    QCOMPARE(contar(remotaClinica, QStringLiteral("sync_change_log")), 1LL);
    QCOMPARE(local.query(QStringLiteral("SELECT sync_state FROM clientes WHERE uuid = ?"),
                         {QVariant(kClienteA)})
                 .front()
                 .values.front()
                 .toString(),
             QStringLiteral("sincronizado"));
}

void TstSyncController::probarConexionYSinSolapamiento()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString rutaRemotaClinica = dir.filePath(QStringLiteral("remota-clinica.db"));
    const QString rutaRemotaBuzon = dir.filePath(QStringLiteral("remota-buzon.db"));
    SqliteExecutor remotaClinica(QStringLiteral("sync_probar_clinica"), rutaRemotaClinica);
    SqliteExecutor remotaBuzon(QStringLiteral("sync_probar_buzon"), rutaRemotaBuzon);
    QVERIFY(aplicarClinic(remotaClinica));
    QVERIFY(aplicarInbox(remotaBuzon));

    SqliteExecutor local(QStringLiteral("sync_probar_local"),
                         dir.filePath(QStringLiteral("local.db")));
    sembrarClinica(local, kClinica);
    sembrarCliente(local, kClienteA, QStringLiteral("Cliente Sondado"));
    const auto secretos = fuzzy::core::crearSecretStoreEnMemoria();

    SyncController* controlador = nullptr;
    bool enganchar = false;
    int llamadasFabrica = 0;
    SyncController::FabricaEjecutor fabrica =
        [&](const QString& url, const QString&, const QString&) -> std::unique_ptr<IQueryExecutor> {
        ++llamadasFabrica;
        IQueryExecutor* real = (url == QLatin1String("libsql://clinica.test"))
                                   ? static_cast<IQueryExecutor*>(&remotaClinica)
                                   : static_cast<IQueryExecutor*>(&remotaBuzon);
        return std::make_unique<EjecutorConGancho>(*real, [&] {
            // Reentrar mientras el primer `sincronizarAhora()` sigue en curso
            // debe salir sin abrir otra conexión ni solapar el motor.
            if (enganchar && controlador != nullptr) {
                controlador->sincronizarAhora();
            }
        });
    };

    SyncController sync(local, *secretos, nullptr, fabrica);
    controlador = &sync;
    sync.setPuedeEditar(true);
    sync.guardarConfiguracion(QStringLiteral("https://clinica.test"),
                              QStringLiteral("https://buzon.test"), QStringLiteral("etnniasoft"),
                              QStringLiteral("aurora"));
    sync.guardarToken(QStringLiteral("token-del-grupo"));

    // La prueba manual sondea clínica y buzón sin escribir nada.
    QCOMPARE(llamadasFabrica, 0);
    sync.probarConexion();
    QVERIFY(sync.pruebaOk());
    QVERIFY(!sync.pruebaResultado().isEmpty());
    QCOMPARE(llamadasFabrica, 2);
    QCOMPARE(sync.estado(), QStringLiteral("pendiente"));

    // Una sincronización crea dos ejecutores; el intento reentrante se ignora.
    QSignalSpy sincronizado(&sync, &SyncController::sincronizado);
    enganchar = true;
    sync.sincronizarAhora();
    QVERIFY2(sync.estado() == QLatin1String("sincronizado"), qPrintable(sync.error()));
    QCOMPARE(llamadasFabrica, 4);
    QCOMPARE(sincronizado.count(), 1);
    QCOMPARE(sync.pendientes(), 0);
    QVERIFY(sync.ultimaSyncMs() > 0);
    QCOMPARE(contar(remotaClinica, QStringLiteral("sync_change_log")), 1LL);
}

void TstSyncController::proyectaPortalesYProcesaSolicitudes()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString rutaRemotaClinica = dir.filePath(QStringLiteral("remota-clinica.db"));
    const QString rutaRemotaBuzon = dir.filePath(QStringLiteral("remota-buzon.db"));
    {
        SqliteExecutor remota(QStringLiteral("sync_portal_remota_clinica"),
                              rutaRemotaClinica);
        QVERIFY(aplicarClinic(remota));
    }
    {
        SqliteExecutor buzon(QStringLiteral("sync_portal_remoto_buzon"), rutaRemotaBuzon);
        QVERIFY(aplicarInbox(buzon));
    }

    SqliteExecutor local(QStringLiteral("sync_portal_local"),
                         dir.filePath(QStringLiteral("local.db")));
    sembrarClinica(local, kClinica);
    QVERIFY(!sembrarCliente(local, kClienteA, QStringLiteral("Dueña Portal")).isEmpty());
    const CuentaPrueba datos = sembrarCuentaConMascota(
        local, kClienteA, kCuenta, kMascota, QStringLiteral("duena@example.com"));
    QVERIFY(datos.cliente_id > 0 && datos.cuenta_id > 0);

    LocalPortalBaseStore bases(dir.filePath(QStringLiteral("portales")));
    const QString portalUuid = crearPortal(local, bases, datos, QStringLiteral("token-portal"));
    QVERIFY(!portalUuid.isEmpty());
    const QDate dia = QDate::currentDate().addDays(10);
    QVERIFY(insertarSolicitudPortal(bases, portalUuid, kSolicitud, kMascota, dia,
                                    QStringLiteral("10:00")));

    const auto secretos = fuzzy::core::crearSecretStoreEnMemoria();
    int conexiones = 0;
    SyncController::FabricaEjecutor fabrica =
        [&](const QString& url, const QString&, const QString&) -> std::unique_ptr<IQueryExecutor> {
        const QString nombre = QStringLiteral("sync_portal_remoto_%1").arg(++conexiones);
        if (url == QLatin1String("libsql://clinica.test")) {
            return std::make_unique<SqliteExecutor>(nombre, rutaRemotaClinica);
        }
        return std::make_unique<SqliteExecutor>(nombre, rutaRemotaBuzon);
    };
    SyncController sync(local, *secretos, &bases, fabrica);
    sync.setPuedeEditar(true);
    sync.guardarConfiguracion(QStringLiteral("https://clinica.test"),
                              QStringLiteral("https://buzon.test"), QStringLiteral("etnniasoft"),
                              QStringLiteral("aurora"));
    sync.guardarToken(QStringLiteral("token-del-grupo"));
    QVERIFY(sync.configurado());

    QCOMPARE(sync.portales().size(), 1);
    QCOMPARE(sync.solicitudesPendientes(), 1);
    const QVariantMap antes = portalEnLista(sync, portalUuid);
    QCOMPARE(antes.value(QStringLiteral("cliente")).toString(),
             QStringLiteral("Dueña Portal"));
    QCOMPARE(antes.value(QStringLiteral("solicitudesPendientes")).toInt(), 1);
    QCOMPARE(antes.value(QStringLiteral("ultimaProyeccion")).toString(),
             QStringLiteral("Nunca"));

    sync.sincronizarAhora();
    QVERIFY2(sync.estado() == QLatin1String("sincronizado"), qPrintable(sync.error()));
    QVERIFY(sync.error().isEmpty());
    QCOMPARE(sync.solicitudesProcesadas(), 1);
    QCOMPARE(sync.solicitudesPendientes(), 0);
    QCOMPARE(contar(local, QStringLiteral("citas")), 1LL);

    const QVariantMap despues = portalEnLista(sync, portalUuid);
    QCOMPARE(despues.value(QStringLiteral("estado")).toString(), QStringLiteral("activo"));
    QVERIFY(despues.value(QStringLiteral("error")).toString().isEmpty());
    QCOMPARE(despues.value(QStringLiteral("solicitudesPendientes")).toInt(), 0);
    QCOMPARE(despues.value(QStringLiteral("solicitudesProcesadas")).toInt(), 1);
    QVERIFY(despues.value(QStringLiteral("filasProyectadas")).toInt() > 0);
    QVERIFY(despues.value(QStringLiteral("ultimaSyncMs")).toLongLong() > 0);
    QVERIFY(despues.value(QStringLiteral("ultimaProyeccion")).toString()
            != QStringLiteral("Nunca"));

    const auto portalFila = local.query(
        QStringLiteral("SELECT ultima_sync_at FROM portales WHERE uuid = ?"),
        {QVariant(portalUuid)});
    QVERIFY(!portalFila.empty() && portalFila.front().values.front().toLongLong() > 0);

    auto portal = bases.abrir(portalUuid);
    QVERIFY(portal != nullptr);
    const auto solicitud = portal->query(
        QStringLiteral("SELECT estado, cita_uuid FROM solicitudes_cita WHERE uuid = ?"),
        {QVariant(kSolicitud)});
    QCOMPARE(solicitud.size(), size_t(1));
    QCOMPARE(solicitud.front().values.at(0).toString(), QStringLiteral("Aceptada"));
    QVERIFY(!solicitud.front().values.at(1).toString().isEmpty());
    QCOMPARE(contar(*portal, QStringLiteral("citas")), 1LL);
    const auto perfil = portal->query(QStringLiteral("SELECT nombre_completo FROM perfil WHERE id = 1"));
    QCOMPARE(perfil.size(), size_t(1));

    // Repetir es idempotente: no duplica la cita ni vuelve a procesar.
    sync.sincronizarAhora();
    QVERIFY2(sync.estado() == QLatin1String("sincronizado"), qPrintable(sync.error()));
    QCOMPARE(sync.solicitudesProcesadas(), 0);
    QCOMPARE(contar(local, QStringLiteral("citas")), 1LL);
    QCOMPARE(contar(*portal, QStringLiteral("citas")), 1LL);
}

void TstSyncController::falloParcialDePortalYReintento()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString rutaRemotaClinica = dir.filePath(QStringLiteral("remota-clinica.db"));
    const QString rutaRemotaBuzon = dir.filePath(QStringLiteral("remota-buzon.db"));
    {
        SqliteExecutor remota(QStringLiteral("sync_parcial_remota_clinica"),
                              rutaRemotaClinica);
        QVERIFY(aplicarClinic(remota));
    }
    {
        SqliteExecutor buzon(QStringLiteral("sync_parcial_remoto_buzon"), rutaRemotaBuzon);
        QVERIFY(aplicarInbox(buzon));
    }

    SqliteExecutor local(QStringLiteral("sync_parcial_local"),
                         dir.filePath(QStringLiteral("local.db")));
    sembrarClinica(local, kClinica);
    QVERIFY(!sembrarCliente(local, kClienteA, QStringLiteral("Dueña Uno")).isEmpty());
    QVERIFY(!sembrarCliente(local, kClienteB, QStringLiteral("Dueño Dos")).isEmpty());
    const CuentaPrueba datosA = sembrarCuentaConMascota(
        local, kClienteA, kCuenta, kMascota, QStringLiteral("uno@example.com"));
    const CuentaPrueba datosB = sembrarCuentaConMascota(
        local, kClienteB, kCuentaB, kMascotaB, QStringLiteral("dos@example.com"));
    QVERIFY(datosA.cuenta_id > 0 && datosB.cuenta_id > 0);

    LocalPortalBaseStore bases(dir.filePath(QStringLiteral("portales")));
    const QString portalA = crearPortal(local, bases, datosA, QStringLiteral("token-a"));
    const QString portalB = crearPortal(local, bases, datosB, QStringLiteral("token-b"));
    QVERIFY(!portalA.isEmpty() && !portalB.isEmpty());
    const QDate dia = QDate::currentDate().addDays(12);
    QVERIFY(insertarSolicitudPortal(bases, portalA, kSolicitud, kMascota, dia,
                                    QStringLiteral("09:00")));
    QVERIFY(insertarSolicitudPortal(bases, portalB, kSolicitudB, kMascotaB, dia,
                                    QStringLiteral("11:00")));

    bool caido = true;
    StoreIntermitente store(bases, portalB, &caido);
    const auto secretos = fuzzy::core::crearSecretStoreEnMemoria();
    int conexiones = 0;
    SyncController::FabricaEjecutor fabrica =
        [&](const QString& url, const QString&, const QString&) -> std::unique_ptr<IQueryExecutor> {
        const QString nombre = QStringLiteral("sync_parcial_remoto_%1").arg(++conexiones);
        if (url == QLatin1String("libsql://clinica.test")) {
            return std::make_unique<SqliteExecutor>(nombre, rutaRemotaClinica);
        }
        return std::make_unique<SqliteExecutor>(nombre, rutaRemotaBuzon);
    };
    SyncController sync(local, *secretos, &store, fabrica);
    sync.setPuedeEditar(true);
    sync.guardarConfiguracion(QStringLiteral("https://clinica.test"),
                              QStringLiteral("https://buzon.test"), QStringLiteral("etnniasoft"),
                              QStringLiteral("aurora"));
    sync.guardarToken(QStringLiteral("token-del-grupo"));

    sync.sincronizarAhora();
    QCOMPARE(sync.estado(), QStringLiteral("parcial"));
    QVERIFY(sync.error().contains(QStringLiteral("Portales")));
    QCOMPARE(sync.solicitudesProcesadas(), 1);
    QCOMPARE(contar(local, QStringLiteral("citas")), 1LL);
    QVERIFY(portalEnLista(sync, portalA).value(QStringLiteral("error")).toString().isEmpty());
    QVERIFY(!portalEnLista(sync, portalB).value(QStringLiteral("error")).toString().isEmpty());

    {
        auto portal = bases.abrir(portalB);
        QVERIFY(portal != nullptr);
        const auto solicitud = portal->query(
            QStringLiteral("SELECT estado FROM solicitudes_cita WHERE uuid = ?"),
            {QVariant(kSolicitudB)});
        QCOMPARE(solicitud.front().values.front().toString(), QStringLiteral("Pendiente"));
    }

    // Al recuperar el portal B, el reintento lo procesa sin duplicar A.
    caido = false;
    sync.sincronizarAhora();
    QVERIFY2(sync.estado() == QLatin1String("sincronizado"), qPrintable(sync.error()));
    QVERIFY(sync.error().isEmpty());
    QCOMPARE(sync.solicitudesProcesadas(), 1);
    QCOMPARE(contar(local, QStringLiteral("citas")), 2LL);
    QVERIFY(portalEnLista(sync, portalB).value(QStringLiteral("error")).toString().isEmpty());

    auto portalAConn = bases.abrir(portalA);
    auto portalBConn = bases.abrir(portalB);
    QVERIFY(portalAConn != nullptr && portalBConn != nullptr);
    QCOMPARE(contar(*portalAConn, QStringLiteral("citas")), 1LL);
    QCOMPARE(contar(*portalBConn, QStringLiteral("citas")), 1LL);
    const auto solicitudB = portalBConn->query(
        QStringLiteral("SELECT estado FROM solicitudes_cita WHERE uuid = ?"),
        {QVariant(kSolicitudB)});
    QCOMPARE(solicitudB.front().values.front().toString(), QStringLiteral("Aceptada"));
}

void TstSyncController::proyectarAhoraYRevocarPortal()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString rutaRemotaClinica = dir.filePath(QStringLiteral("remota-clinica.db"));
    const QString rutaRemotaBuzon = dir.filePath(QStringLiteral("remota-buzon.db"));
    {
        SqliteExecutor remota(QStringLiteral("sync_manual_remota_clinica"),
                              rutaRemotaClinica);
        QVERIFY(aplicarClinic(remota));
    }
    {
        SqliteExecutor buzon(QStringLiteral("sync_manual_remoto_buzon"), rutaRemotaBuzon);
        QVERIFY(aplicarInbox(buzon));
    }

    SqliteExecutor local(QStringLiteral("sync_manual_local"),
                         dir.filePath(QStringLiteral("local.db")));
    sembrarClinica(local, kClinica);
    QVERIFY(!sembrarCliente(local, kClienteA, QStringLiteral("Dueña Manual")).isEmpty());
    const CuentaPrueba datos = sembrarCuentaConMascota(
        local, kClienteA, kCuenta, kMascota, QStringLiteral("manual@example.com"));
    QVERIFY(datos.cuenta_id > 0);

    LocalPortalBaseStore bases(dir.filePath(QStringLiteral("portales")));
    const QString portalUuid = crearPortal(local, bases, datos, QStringLiteral("token-manual"));
    QVERIFY(!portalUuid.isEmpty());
    const QDate dia = QDate::currentDate().addDays(15);
    QVERIFY(insertarSolicitudPortal(bases, portalUuid, kSolicitud, kMascota, dia,
                                    QStringLiteral("10:30")));

    const auto secretos = fuzzy::core::crearSecretStoreEnMemoria();
    QVERIFY(secretos->guardar(fuzzy::core::claves::tokenNodoPortal(portalUuid),
                              QStringLiteral("token-nodo-portal")));
    int conexiones = 0;
    SyncController::FabricaEjecutor fabrica =
        [&](const QString& url, const QString&, const QString&) -> std::unique_ptr<IQueryExecutor> {
        const QString nombre = QStringLiteral("sync_manual_remoto_%1").arg(++conexiones);
        if (url == QLatin1String("libsql://clinica.test")) {
            return std::make_unique<SqliteExecutor>(nombre, rutaRemotaClinica);
        }
        return std::make_unique<SqliteExecutor>(nombre, rutaRemotaBuzon);
    };
    SyncController sync(local, *secretos, &bases, fabrica);
    sync.setPuedeEditar(true);
    sync.guardarConfiguracion(QStringLiteral("https://clinica.test"),
                              QStringLiteral("https://buzon.test"), QStringLiteral("etnniasoft"),
                              QStringLiteral("aurora"));
    sync.guardarToken(QStringLiteral("token-del-grupo"));

    // Revocar exige Admin.
    sync.setPuedeEditar(false);
    sync.revocarPortal(portalUuid);
    QVERIFY(sync.error().contains(QStringLiteral("administrador")));
    QCOMPARE(portalEnLista(sync, portalUuid).value(QStringLiteral("estado")).toString(),
             QStringLiteral("activo"));

    sync.setPuedeEditar(true);
    sync.proyectarAhora(portalUuid);
    QVERIFY2(sync.error().isEmpty(), qPrintable(sync.error()));
    QCOMPARE(sync.estado(), QStringLiteral("pendiente"));
    QCOMPARE(sync.solicitudesProcesadas(), 1);
    QCOMPARE(sync.solicitudesPendientes(), 0);
    QCOMPARE(contar(local, QStringLiteral("citas")), 1LL);
    QVERIFY(sync.ultimaSyncMs() == 0); // la proyección manual no simula sync completa

    // Una segunda solicitud queda pendiente y no debe procesarse tras revocar.
    const QString solicitudDos = QStringLiteral("f0000000-0000-4000-8000-000000000002");
    QVERIFY(insertarSolicitudPortal(bases, portalUuid, solicitudDos, kMascota,
                                    dia.addDays(1), QStringLiteral("11:30")));
    QCOMPARE(sync.solicitudesPendientes(), 0); // la lista se refresca al siguiente estado
    sync.cargar();
    QCOMPARE(sync.solicitudesPendientes(), 1);

    sync.revocarPortal(portalUuid);
    QVERIFY2(sync.error().isEmpty(), qPrintable(sync.error()));
    QCOMPARE(portalEnLista(sync, portalUuid).value(QStringLiteral("estado")).toString(),
             QStringLiteral("revocado"));
    QVERIFY(secretos->leer(fuzzy::core::claves::tokenNodoPortal(portalUuid)).isEmpty());
    QCOMPARE(sync.solicitudesPendientes(), 0);

    sync.sincronizarAhora();
    QVERIFY2(sync.estado() == QLatin1String("sincronizado"), qPrintable(sync.error()));
    QCOMPARE(sync.solicitudesProcesadas(), 0);
    QCOMPARE(contar(local, QStringLiteral("citas")), 1LL);
    auto portal = bases.abrir(portalUuid);
    QVERIFY(portal != nullptr);
    const auto solicitud = portal->query(
        QStringLiteral("SELECT estado FROM solicitudes_cita WHERE uuid = ?"),
        {QVariant(solicitudDos)});
    QCOMPARE(solicitud.front().values.front().toString(), QStringLiteral("Pendiente"));

    sync.proyectarAhora(portalUuid);
    QVERIFY(sync.error().contains(QStringLiteral("no está activo")));
    sync.proyectarAhora(QStringLiteral("99999999-9999-4999-8999-999999999999"));
    QVERIFY(sync.error().contains(QStringLiteral("no existe")));
}

QTEST_GUILESS_MAIN(TstSyncController)

#include "tst_sync_controller.moc"

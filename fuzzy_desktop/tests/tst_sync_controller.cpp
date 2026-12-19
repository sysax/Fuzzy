#include "fuzzy/core/MigrationRunner.h"
#include "fuzzy/core/SecretStore.h"
#include "fuzzy/core/SqliteExecutor.h"
#include "sync/SyncController.h"

#include <QDateTime>
#include <QFile>
#include <QSignalSpy>
#include <QSqlDatabase>
#include <QTemporaryDir>
#include <QtTest>

#include <memory>

using fuzzy::core::ExecResult;
using fuzzy::core::IQueryExecutor;
using fuzzy::core::MigrationRunner;
using fuzzy::core::QueryRow;
using fuzzy::core::SecretStore;
using fuzzy::core::SqliteExecutor;
using fuzzy::desktop::SyncController;

namespace {

const QString kClinica = QStringLiteral("aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaa1");
const QString kClienteA = QStringLiteral("11111111-1111-4111-8111-111111111111");
const QString kClienteB = QStringLiteral("22222222-2222-4222-8222-222222222222");
const QString kAlta = QStringLiteral("33333333-3333-4333-8333-333333333333");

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

QTEST_GUILESS_MAIN(TstSyncController)

#include "tst_sync_controller.moc"

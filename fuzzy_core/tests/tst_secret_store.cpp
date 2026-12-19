#include "TestSupport.h"

#include "fuzzy/core/ConfiguracionStore.h"
#include "fuzzy/core/SecretStore.h"

#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

using fuzzy::core::ConfiguracionStore;
using fuzzy::core::SecretStore;
using fuzzy::core::SqliteExecutor;
namespace claves = fuzzy::core::claves;
using namespace fuzzy::test;

class TstSecretStore : public QObject
{
    Q_OBJECT

private slots:
    void enMemoriaGuardaLeeYBorra();
    void claveVaciaFalla();
    void clavesCanonicas();
    void elTokenNoTocaLaBaseNiElDisco();
    void elBackendDelSistemaFallaCerrado();
};

void TstSecretStore::enMemoriaGuardaLeeYBorra()
{
    const auto store = fuzzy::core::crearSecretStoreEnMemoria();
    QVERIFY(store != nullptr);
    QVERIFY(store->disponible());
    QCOMPARE(store->nombreBackend(), QStringLiteral("memoria"));

    const QString clave = claves::tokenClinica(QStringLiteral("clinica-1"));
    QString error;

    // Leer algo que no existe no es un error: devuelve vacío.
    QCOMPARE(store->leer(clave, &error), QString());
    QVERIFY(error.isEmpty());

    QVERIFY2(store->guardar(clave, QStringLiteral("token-secreto"), &error),
             qPrintable(error));
    QCOMPARE(store->leer(clave), QStringLiteral("token-secreto"));

    // Reemplazar el token no crea una segunda entrada.
    QVERIFY(store->guardar(clave, QStringLiteral("token-nuevo")));
    QCOMPARE(store->leer(clave), QStringLiteral("token-nuevo"));

    QVERIFY(store->borrar(clave));
    QCOMPARE(store->leer(clave), QString());

    // Borrar dos veces es no-op.
    QVERIFY(store->borrar(clave));
}

void TstSecretStore::claveVaciaFalla()
{
    const auto store = fuzzy::core::crearSecretStoreEnMemoria();
    QString error;

    QVERIFY(!store->guardar(QString(), QStringLiteral("x"), &error));
    QVERIFY(!error.isEmpty());

    error.clear();
    QVERIFY(!store->borrar(QString(), &error));
    QVERIFY(!error.isEmpty());

    error.clear();
    QCOMPARE(store->leer(QString(), &error), QString());
    QVERIFY(!error.isEmpty());
}

void TstSecretStore::clavesCanonicas()
{
    const QString clinica = QStringLiteral("55555555-5555-4555-8555-555555555501");
    const QString portal = QStringLiteral("77777777-7777-4777-8777-777777777701");

    QCOMPARE(claves::tokenClinica(clinica),
             QStringLiteral("clinic/55555555-5555-4555-8555-555555555501/token"));
    QCOMPARE(claves::tokenBuzon(clinica),
             QStringLiteral("clinic/55555555-5555-4555-8555-555555555501/inbox_token"));
    QCOMPARE(claves::tokenPlataforma(clinica),
             QStringLiteral("clinic/55555555-5555-4555-8555-555555555501/platform_token"));
    QCOMPARE(claves::tokenNodoPortal(portal),
             QStringLiteral("portal/77777777-7777-4777-8777-777777777701/node_token"));
}

void TstSecretStore::elTokenNoTocaLaBaseNiElDisco()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString ruta = dir.filePath(QStringLiteral("clinic.db"));

    SqliteExecutor db(nuevaConexion(QStringLiteral("secretos")), ruta);
    QVERIFY(aplicarEsquema(db, QStringLiteral("clinic")));

    const auto store = fuzzy::core::crearSecretStoreEnMemoria();
    const QString token = QStringLiteral("eyJhbGciOiJIUzI1NiJ9.secreto-de-prueba");
    QVERIFY(store->guardar(claves::tokenClinica(QStringLiteral("clinica-1")), token));

    // La configuración del nodo sí vive en la base; el token no.
    ConfiguracionStore config(db);
    QVERIFY(config.guardar(QStringLiteral("sync.clinic_url"),
                           QStringLiteral("libsql://fuzzy-clinic-1.turso.io")));

    const auto filas = db.query(QStringLiteral("SELECT clave, valor FROM configuracion"));
    QCOMPARE(filas.size(), size_t(1));
    for (const auto& fila : filas) {
        for (const QVariant& valor : fila.values) {
            QVERIFY(!valor.toString().contains(QStringLiteral("secreto-de-prueba")));
        }
    }

    QFile archivo(ruta);
    QVERIFY(archivo.open(QIODevice::ReadOnly));
    QVERIFY(!archivo.readAll().contains(token.toUtf8()));
}

void TstSecretStore::elBackendDelSistemaFallaCerrado()
{
    const auto store = fuzzy::core::crearSecretStoreDelSistema();
    QVERIFY(store != nullptr);
    QVERIFY(!store->nombreBackend().isEmpty());

    if (store->disponible()) {
        // En un escritorio con llavero real no se escribe nada: el test solo
        // verifica que el backend se identifica y responde.
        QSKIP("hay un llavero real disponible; no se escribe en él desde los tests");
    }

    // Sin llavero: guardar falla y leer no inventa un secreto.
    QString error;
    QVERIFY(!store->guardar(QStringLiteral("clinic/x/token"), QStringLiteral("y"), &error));
    QVERIFY(!error.isEmpty());
    QCOMPARE(store->leer(QStringLiteral("clinic/x/token")), QString());
}

QTEST_GUILESS_MAIN(TstSecretStore)

#include "tst_secret_store.moc"

#include "TestSupport.h"

#include "fuzzy/core/ConfiguracionStore.h"

#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

using fuzzy::core::ConfiguracionStore;
using fuzzy::core::SqliteExecutor;
using namespace fuzzy::test;

class TstConfiguracion : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();

    void laMigracionCreaLaTabla();
    void laMigracionEsIdempotente();
    void guardaYLeeValores();
    void rechazaClavesQueParecenSecretos();
    void rechazaValoresConCredenciales();
    void borrarEsNoOpSiNoExiste();

private:
    QTemporaryDir dir_;
    QString ruta_;
    std::unique_ptr<SqliteExecutor> db_;
};

void TstConfiguracion::initTestCase()
{
    QVERIFY(dir_.isValid());
    ruta_ = dir_.filePath(QStringLiteral("clinic.db"));
    db_ = std::make_unique<SqliteExecutor>(nuevaConexion(QStringLiteral("configuracion")),
                                           ruta_);
    QVERIFY(aplicarEsquema(*db_, QStringLiteral("clinic")));
}

void TstConfiguracion::laMigracionCreaLaTabla()
{
    ConfiguracionStore config(*db_);
    QVERIFY(config.disponible());
    QVERIFY(existeTabla(*db_, QStringLiteral("configuracion")));
    QVERIFY(existeColumna(*db_, QStringLiteral("configuracion"), QStringLiteral("clave")));
    QVERIFY(existeColumna(*db_, QStringLiteral("configuracion"), QStringLiteral("valor")));
    QVERIFY(existeColumna(*db_, QStringLiteral("configuracion"),
                          QStringLiteral("actualizado_at")));
}

void TstConfiguracion::laMigracionEsIdempotente()
{
    // Volver a aplicar el runner no repite la versión…
    const MigrationRunner runner(migracionesDir() + QStringLiteral("/clinic"));
    QVERIFY(runner.aplicar(*db_));
    QCOMPARE(runner.versionActual(), QStringLiteral("0007"));

    // …y volver a ejecutar el SQL 0007 a mano tampoco rompe: la tabla usa
    // `IF NOT EXISTS` para que reproducir un incidente sea seguro.
    QFile archivo(migracionesDir()
                  + QStringLiteral("/clinic/0007_configuracion.sql"));
    QVERIFY(archivo.open(QIODevice::ReadOnly));
    const QString sql = QString::fromUtf8(archivo.readAll());
    QVERIFY(db_->execute(sql).ok);
    QVERIFY(db_->execute(sql).ok);
    QCOMPARE(contar(*db_, QStringLiteral("configuracion")), 0LL);
}

void TstConfiguracion::guardaYLeeValores()
{
    ConfiguracionStore config(*db_);
    QVERIFY(config.guardar(QStringLiteral("sync.clinic_url"),
                           QStringLiteral("libsql://fuzzy-clinic-1.turso.io")));
    QVERIFY(config.guardar(QStringLiteral("sync.inbox_url"),
                           QStringLiteral("libsql://fuzzy-inbox-1.turso.io")));
    QVERIFY(config.guardar(QStringLiteral("sync.slug"),
                           QStringLiteral("fuzzy-clinic-1")));

    QCOMPARE(config.leer(QStringLiteral("sync.clinic_url")),
             QStringLiteral("libsql://fuzzy-clinic-1.turso.io"));
    QCOMPARE(config.leer(QStringLiteral("sync.org")), QString());
    QCOMPARE(config.leer(QStringLiteral("sync.org"), QStringLiteral("etnniasoft")),
             QStringLiteral("etnniasoft"));

    // Guardar dos veces actualiza, no duplica.
    QVERIFY(config.guardar(QStringLiteral("sync.slug"), QStringLiteral("otra-sede")));
    QCOMPARE(config.leer(QStringLiteral("sync.slug")), QStringLiteral("otra-sede"));
    QCOMPARE(config.todo().size(), 3);

    QVERIFY(config.borrar(QStringLiteral("sync.slug")));
    QCOMPARE(config.leer(QStringLiteral("sync.slug")), QString());
}

void TstConfiguracion::rechazaClavesQueParecenSecretos()
{
    ConfiguracionStore config(*db_);
    QString error;

    for (const QString& clave : {QStringLiteral("sync.token"),
                                 QStringLiteral("clinic.inbox_token"),
                                 QStringLiteral("platform_secret"),
                                 QStringLiteral("sync.password"),
                                 QStringLiteral("api_key")}) {
        QVERIFY2(!config.guardar(clave, QStringLiteral("x"), &error), qPrintable(clave));
        QVERIFY(!error.isEmpty());
        QVERIFY(!ConfiguracionStore::clavePermitida(clave));
    }

    QVERIFY(!ConfiguracionStore::clavePermitida(QString()));
    QVERIFY(!ConfiguracionStore::clavePermitida(QStringLiteral("Sync.URL")));
    QVERIFY(!ConfiguracionStore::clavePermitida(QStringLiteral("sync url")));
    QVERIFY(ConfiguracionStore::clavePermitida(QStringLiteral("sync.clinic_url")));
}

void TstConfiguracion::rechazaValoresConCredenciales()
{
    ConfiguracionStore config(*db_);
    QString error;

    const QString conToken =
        QStringLiteral("libsql://fuzzy-clinic.turso.io?authToken=eyJhbGciOi");
    QVERIFY(!config.guardar(QStringLiteral("sync.clinic_url"), conToken, &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(!ConfiguracionStore::valorPermitido(conToken));
    QVERIFY(!ConfiguracionStore::valorPermitido(
        QStringLiteral("libsql://usuario:clave@fuzzy-clinic.turso.io")));
    QVERIFY(!ConfiguracionStore::valorPermitido(QStringLiteral("Bearer abc123")));

    QVERIFY(ConfiguracionStore::valorPermitido(
        QStringLiteral("libsql://fuzzy-clinic-1-etnniasoft.turso.io")));
    QVERIFY(ConfiguracionStore::valorPermitido(QString()));
}

void TstConfiguracion::borrarEsNoOpSiNoExiste()
{
    ConfiguracionStore config(*db_);
    QString error;
    QVERIFY(config.borrar(QStringLiteral("sync.inexistente"), &error));
    QVERIFY(error.isEmpty());
}

QTEST_GUILESS_MAIN(TstConfiguracion)

#include "tst_configuracion.moc"

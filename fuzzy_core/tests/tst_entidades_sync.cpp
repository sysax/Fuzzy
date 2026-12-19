#include "TestSupport.h"

#include "fuzzy/core/SyncEntities.h"

#include <QTemporaryDir>
#include <QtTest>

using fuzzy::core::EntidadSync;
using fuzzy::core::SqliteExecutor;
using fuzzy::core::entidadesSync;
using namespace fuzzy::test;

// Guardia del catálogo de sync: toda entidad replicable debe existir en la
// base de la clínica con las columnas que el motor necesita. Si una migración
// futura añade una tabla sin estas columnas, el push fallaría en producción y
// no en el test.
class TstEntidadesSync : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();

    void cadaTablaExisteConColumnasDeSync();
    void elCatalogoNoEstaVacioYNoSeRepite();

private:
    QTemporaryDir dir_;
    std::unique_ptr<SqliteExecutor> db_;
};

void TstEntidadesSync::initTestCase()
{
    QVERIFY(dir_.isValid());
    db_ = std::make_unique<SqliteExecutor>(nuevaConexion(QStringLiteral("entidades")),
                                           dir_.filePath(QStringLiteral("clinic.db")));
    QVERIFY(aplicarEsquema(*db_, QStringLiteral("clinic")));
}

void TstEntidadesSync::cadaTablaExisteConColumnasDeSync()
{
    const QList<EntidadSync>& catalogo = entidadesSync();
    QVERIFY(!catalogo.isEmpty());

    for (const EntidadSync& entidad : catalogo) {
        QVERIFY2(existeTabla(*db_, entidad.tabla),
                 qPrintable(QStringLiteral("falta la tabla %1 de la entidad %2")
                                .arg(entidad.tabla, entidad.nombre)));
        QVERIFY2(existeColumna(*db_, entidad.tabla, QStringLiteral("uuid")),
                 qPrintable(entidad.tabla + QStringLiteral(" no tiene uuid")));
        QVERIFY2(existeColumna(*db_, entidad.tabla, QStringLiteral("updated_at")),
                 qPrintable(entidad.tabla + QStringLiteral(" no tiene updated_at")));
        QVERIFY2(existeColumna(*db_, entidad.tabla, QStringLiteral("sync_state")),
                 qPrintable(entidad.tabla + QStringLiteral(" no tiene sync_state")));

        // El payload se construye a partir de `columnas`: uuid y updated_at
        // deben estar ahí o el motor no podría ordenar ni resolver la fila.
        QVERIFY2(entidad.columnas.contains(QStringLiteral("uuid")),
                 qPrintable(entidad.nombre + QStringLiteral(" no replica uuid")));
        QVERIFY2(entidad.columnas.contains(QStringLiteral("updated_at")),
                 qPrintable(entidad.nombre + QStringLiteral(" no replica updated_at")));

        for (const auto& referencia : entidad.referencias) {
            QVERIFY2(existeColumna(*db_, entidad.tabla, referencia.columna),
                     qPrintable(QStringLiteral("%1 no tiene la columna de referencia %2")
                                    .arg(entidad.tabla, referencia.columna)));
        }
    }
}

void TstEntidadesSync::elCatalogoNoEstaVacioYNoSeRepite()
{
    QSet<QString> nombres;
    for (const EntidadSync& entidad : entidadesSync()) {
        QVERIFY2(!nombres.contains(entidad.nombre),
                 qPrintable(QStringLiteral("entidad duplicada: %1").arg(entidad.nombre)));
        nombres.insert(entidad.nombre);
    }
}

QTEST_GUILESS_MAIN(TstEntidadesSync)

#include "tst_entidades_sync.moc"

#include "TestSupport.h"

#include "fuzzy/core/BuzonService.h"

#include <QTemporaryDir>
#include <QtTest>

using fuzzy::core::BuzonService;
using fuzzy::core::SqliteExecutor;
using namespace fuzzy::test;

namespace {

const QString kClinica = QStringLiteral("cccccccc-cccc-4ccc-8ccc-ccccccccccc1");
const QString kOtraClinica = QStringLiteral("dddddddd-dddd-4ddd-8ddd-ddddddddddd2");
const QString kAlta = QStringLiteral("eeeeeeee-eeee-4eee-8eee-eeeeeeeeeee1");

// El buzón vive en otra base (Turso en producción) y el teléfono escribe por
// una conexión distinta a la del nodo. Este test reproduce esa separación:
// tres conexiones al mismo archivo, sin estado compartido en memoria.
void sembrarAlta(IQueryExecutor& buzon, const QString& uuid, const QString& clinica_uuid,
                 const QString& nombre, const QString& telefono, const QString& mascota)
{
    QVERIFY(buzon.execute(
                      QStringLiteral("INSERT INTO altas "
                                     "(uuid, clinica_uuid, nombre, correo, telefono, mascota, "
                                     " motivo, franja, creada_at) "
                                     "VALUES (?, ?, ?, NULL, ?, ?, 'Control', '09:30', ?)"),
                      {QVariant(uuid), QVariant(clinica_uuid), QVariant(nombre),
                       QVariant(telefono), QVariant(mascota),
                       QVariant::fromValue<qint64>(1700000000000LL)})
                 .ok);
}

} // namespace

class TstBuzonRemoto : public QObject
{
    Q_OBJECT

private slots:
    void elNodoConsumeElAltaUnaSolaVez();
    void reinsertarElMismoAltaNoDuplica();
    void noTocaAltasDeOtraClinica();
};

void TstBuzonRemoto::elNodoConsumeElAltaUnaSolaVez()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString rutaBuzon = dir.filePath(QStringLiteral("inbox.db"));

    // La "nube": base del buzón creada por el teléfono.
    {
        SqliteExecutor remoto(nuevaConexion(QStringLiteral("buzon_remoto")), rutaBuzon);
        QVERIFY(aplicarEsquema(remoto, QStringLiteral("inbox")));
        sembrarAlta(remoto, kAlta, kClinica, QStringLiteral("Ana Uno"),
                    QStringLiteral("3001111111"), QStringLiteral("Luna"));
    }

    SqliteExecutor clinica(nuevaConexion(QStringLiteral("buzon_remoto_clinica")),
                           dir.filePath(QStringLiteral("clinic.db")));
    QVERIFY(aplicarEsquema(clinica, QStringLiteral("clinic")));
    QVERIFY(clinica.execute(
                      QStringLiteral("INSERT INTO clinicas (uuid, nombre, zona_horaria, "
                                     "created_at, updated_at, activa, sync_state) "
                                     "VALUES (?, 'Clínica Sur', 'America/Bogota', 1, 1, 1, "
                                     "'pendiente')"),
                      {QVariant(kClinica)})
                .ok);

    // El nodo abre su propia conexión al buzón remoto.
    SqliteExecutor buzonNodo(nuevaConexion(QStringLiteral("buzon_remoto_nodo")), rutaBuzon);

    BuzonService servicio(buzonNodo, &clinica);
    const auto primera = servicio.recolectar(kClinica);
    QVERIFY2(primera.ok, qPrintable(primera.errores.join(QStringLiteral(" | "))));
    QCOMPARE(primera.procesadas, 1);
    QCOMPARE(primera.altas.size(), 1);
    QCOMPARE(primera.altas.front().alta_uuid, kAlta);

    QCOMPARE(contar(clinica, QStringLiteral("clientes")), 1LL);
    QCOMPARE(contar(clinica, QStringLiteral("mascotas")), 1LL);
    QCOMPARE(contar(clinica, QStringLiteral("citas")), 1LL);

    // La fila desaparece del buzón: otra conexión ya no la ve.
    {
        SqliteExecutor tercero(nuevaConexion(QStringLiteral("buzon_remoto_lector")), rutaBuzon);
        QCOMPARE(contar(tercero, QStringLiteral("altas")), 0LL);
    }

    // Un segundo ciclo no vuelve a procesar ni a crear nada.
    const auto segunda = servicio.recolectar(kClinica);
    QVERIFY(segunda.ok);
    QCOMPARE(segunda.procesadas, 0);
    QCOMPARE(contar(clinica, QStringLiteral("clientes")), 1LL);
    QCOMPARE(contar(clinica, QStringLiteral("mascotas")), 1LL);
    QCOMPARE(contar(clinica, QStringLiteral("citas")), 1LL);
}

void TstBuzonRemoto::reinsertarElMismoAltaNoDuplica()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString rutaBuzon = dir.filePath(QStringLiteral("inbox.db"));

    SqliteExecutor buzon(nuevaConexion(QStringLiteral("buzon_reinserta")), rutaBuzon);
    QVERIFY(aplicarEsquema(buzon, QStringLiteral("inbox")));
    SqliteExecutor clinica(nuevaConexion(QStringLiteral("buzon_reinserta_clinica")),
                           dir.filePath(QStringLiteral("clinic.db")));
    QVERIFY(aplicarEsquema(clinica, QStringLiteral("clinic")));
    QVERIFY(clinica.execute(
                      QStringLiteral("INSERT INTO clinicas (uuid, nombre, zona_horaria, "
                                     "created_at, updated_at, activa, sync_state) "
                                     "VALUES (?, 'Clínica Sur', 'America/Bogota', 1, 1, 1, "
                                     "'pendiente')"),
                      {QVariant(kClinica)})
                .ok);

    sembrarAlta(buzon, kAlta, kClinica, QStringLiteral("Ana Uno"),
                QStringLiteral("3001111111"), QStringLiteral("Luna"));

    BuzonService servicio(buzon, &clinica);
    QVERIFY(servicio.recolectar(kClinica).ok);

    // Reintento tras un corte: el teléfono reintenta el mismo alta y la fila
    // vuelve al buzón. Los uuid se derivan del alta, así que no se duplica.
    sembrarAlta(buzon, kAlta, kClinica, QStringLiteral("Ana Uno"),
                QStringLiteral("3001111111"), QStringLiteral("Luna"));
    const auto segunda = servicio.recolectar(kClinica);
    QVERIFY2(segunda.ok, qPrintable(segunda.errores.join(QStringLiteral(" | "))));
    QCOMPARE(segunda.procesadas, 1);

    QCOMPARE(contar(clinica, QStringLiteral("clientes")), 1LL);
    QCOMPARE(contar(clinica, QStringLiteral("mascotas")), 1LL);
    QCOMPARE(contar(clinica, QStringLiteral("citas")), 1LL);
    QCOMPARE(contar(buzon, QStringLiteral("altas")), 0LL);
}

void TstBuzonRemoto::noTocaAltasDeOtraClinica()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString rutaBuzon = dir.filePath(QStringLiteral("inbox.db"));

    SqliteExecutor buzon(nuevaConexion(QStringLiteral("buzon_ajena")), rutaBuzon);
    QVERIFY(aplicarEsquema(buzon, QStringLiteral("inbox")));
    SqliteExecutor clinica(nuevaConexion(QStringLiteral("buzon_ajena_clinica")),
                           dir.filePath(QStringLiteral("clinic.db")));
    QVERIFY(aplicarEsquema(clinica, QStringLiteral("clinic")));
    QVERIFY(clinica.execute(
                      QStringLiteral("INSERT INTO clinicas (uuid, nombre, zona_horaria, "
                                     "created_at, updated_at, activa, sync_state) "
                                     "VALUES (?, 'Clínica Sur', 'America/Bogota', 1, 1, 1, "
                                     "'pendiente')"),
                      {QVariant(kClinica)})
                .ok);

    sembrarAlta(buzon, QStringLiteral("ffffffff-ffff-4fff-8fff-fffffffffff1"), kOtraClinica,
                QStringLiteral("Otra Sede"), QStringLiteral("3009999999"),
                QStringLiteral("Nube"));

    BuzonService servicio(buzon, &clinica);
    const auto resultado = servicio.recolectar(kClinica);
    QVERIFY(resultado.ok);
    QCOMPARE(resultado.procesadas, 0);
    QCOMPARE(contar(clinica, QStringLiteral("clientes")), 0LL);
    QCOMPARE(contar(buzon, QStringLiteral("altas")), 1LL);
}

QTEST_GUILESS_MAIN(TstBuzonRemoto)

#include "tst_buzon_remoto.moc"

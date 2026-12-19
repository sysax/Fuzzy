#include "fuzzy/core/ConfiguracionStore.h"

#include <QDateTime>
#include <QRegularExpression>
#include <QStringList>
#include <QVariant>

namespace fuzzy::core {

namespace {

const QStringList& palabrasReservadas()
{
    static const QStringList lista = {
        QStringLiteral("token"),      QStringLiteral("secret"),
        QStringLiteral("password"),   QStringLiteral("contrasena"),
        QStringLiteral("credential"), QStringLiteral("apikey"),
        QStringLiteral("api_key"),    QStringLiteral("private_key"),
    };
    return lista;
}

QString minusculas(const QString& texto)
{
    return texto.toLower();
}

} // namespace

ConfiguracionStore::ConfiguracionStore(IQueryExecutor& db) : db_(db) {}

bool ConfiguracionStore::disponible() const
{
    const auto filas = db_.query(
        QStringLiteral("SELECT name FROM sqlite_master WHERE type = 'table' AND name = ?"),
        {QVariant(QStringLiteral("configuracion"))});
    return !filas.empty();
}

QString ConfiguracionStore::leer(const QString& clave, const QString& porDefecto) const
{
    const auto filas = db_.query(
        QStringLiteral("SELECT valor FROM configuracion WHERE clave = ?"),
        {QVariant(clave)});
    if (filas.empty() || filas.front().values.empty()) {
        return porDefecto;
    }
    return filas.front().values.front().toString();
}

QVariantMap ConfiguracionStore::todo() const
{
    QVariantMap valores;
    const auto filas = db_.query(QStringLiteral("SELECT clave, valor FROM configuracion"));
    for (const auto& fila : filas) {
        if (fila.values.size() >= 2) {
            valores.insert(fila.values.at(0).toString(), fila.values.at(1).toString());
        }
    }
    return valores;
}

bool ConfiguracionStore::guardar(const QString& clave, const QString& valor, QString* error)
{
    if (!clavePermitida(clave)) {
        if (error != nullptr) {
            *error = QStringLiteral("clave de configuración no permitida: %1").arg(clave);
        }
        return false;
    }
    if (!valorPermitido(valor)) {
        if (error != nullptr) {
            *error = QStringLiteral("el valor de %1 parece contener una credencial").arg(clave);
        }
        return false;
    }

    const ExecResult resultado = db_.execute(
        QStringLiteral("INSERT INTO configuracion (clave, valor, actualizado_at) "
                       "VALUES (?, ?, ?) "
                       "ON CONFLICT(clave) DO UPDATE SET valor = excluded.valor, "
                       "actualizado_at = excluded.actualizado_at"),
        {QVariant(clave), QVariant(valor),
         QVariant::fromValue(QDateTime::currentMSecsSinceEpoch())});
    if (!resultado.ok && error != nullptr) {
        *error = QStringLiteral("no se pudo guardar %1").arg(clave);
    }
    return resultado.ok;
}

bool ConfiguracionStore::borrar(const QString& clave, QString* error)
{
    const ExecResult resultado = db_.execute(
        QStringLiteral("DELETE FROM configuracion WHERE clave = ?"), {QVariant(clave)});
    if (!resultado.ok && error != nullptr) {
        *error = QStringLiteral("no se pudo borrar %1").arg(clave);
    }
    return resultado.ok;
}

bool ConfiguracionStore::clavePermitida(const QString& clave)
{
    static const QRegularExpression formato(QStringLiteral("^[a-z][a-z0-9_.-]{0,63}$"));
    if (!formato.match(clave).hasMatch()) {
        return false;
    }
    const QString plana = minusculas(clave);
    for (const QString& palabra : palabrasReservadas()) {
        if (plana.contains(palabra)) {
            return false;
        }
    }
    return true;
}

bool ConfiguracionStore::valorPermitido(const QString& valor)
{
    const QString plana = minusculas(valor);
    for (const QString& marca :
         {QStringLiteral("authtoken"), QStringLiteral("token="), QStringLiteral("bearer ")}) {
        if (plana.contains(marca)) {
            return false;
        }
    }
    // `esquema://usuario:clave@host` lleva credenciales dentro de la URL.
    static const QRegularExpression credencial(
        QStringLiteral("^[a-zA-Z][a-zA-Z0-9+.-]*://[^/@\\s]*@"));
    return !credencial.match(valor).hasMatch();
}

} // namespace fuzzy::core

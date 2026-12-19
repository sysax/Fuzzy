#include "fuzzy/core/SecretStore.h"

#include <QHash>

namespace fuzzy::core {

namespace {

class SecretStoreEnMemoria final : public SecretStore
{
public:
    QString nombreBackend() const override { return QStringLiteral("memoria"); }
    bool disponible() const override { return true; }

    QString leer(const QString& clave, QString* error) override
    {
        if (clave.isEmpty()) {
            if (error != nullptr) {
                *error = QStringLiteral("clave vacía");
            }
            return {};
        }
        return secretos_.value(clave);
    }

    bool guardar(const QString& clave, const QString& secreto, QString* error) override
    {
        if (clave.isEmpty()) {
            if (error != nullptr) {
                *error = QStringLiteral("clave vacía");
            }
            return false;
        }
        secretos_.insert(clave, secreto);
        return true;
    }

    bool borrar(const QString& clave, QString* error) override
    {
        if (clave.isEmpty()) {
            if (error != nullptr) {
                *error = QStringLiteral("clave vacía");
            }
            return false;
        }
        secretos_.remove(clave);
        return true;
    }

private:
    QHash<QString, QString> secretos_;
};

// Plataforma sin llavero implementado (macOS queda para cuando entre en el
// piloto). Se comporta como un llavero ausente: leer vacío, guardar falla.
class SecretStoreSinLlavero final : public SecretStore
{
public:
    QString nombreBackend() const override { return QStringLiteral("ninguno"); }
    bool disponible() const override { return false; }

    QString leer(const QString& clave, QString* error) override
    {
        Q_UNUSED(clave);
        if (error != nullptr) {
            *error = sinLlavero();
        }
        return {};
    }

    bool guardar(const QString& clave, const QString& secreto, QString* error) override
    {
        Q_UNUSED(clave);
        Q_UNUSED(secreto);
        if (error != nullptr) {
            *error = sinLlavero();
        }
        return false;
    }

    bool borrar(const QString& clave, QString* error) override
    {
        Q_UNUSED(clave);
        if (error != nullptr) {
            *error = sinLlavero();
        }
        return false;
    }

private:
    static QString sinLlavero()
    {
        return QStringLiteral("esta plataforma aún no tiene llavero implementado");
    }
};

} // namespace

#if defined(Q_OS_LINUX)
std::unique_ptr<SecretStore> crearSecretStoreSecretService();
#elif defined(Q_OS_WIN)
std::unique_ptr<SecretStore> crearSecretStoreCredencialesWindows();
#endif

std::unique_ptr<SecretStore> crearSecretStoreDelSistema()
{
#if defined(Q_OS_LINUX)
    return crearSecretStoreSecretService();
#elif defined(Q_OS_WIN)
    return crearSecretStoreCredencialesWindows();
#else
    return std::make_unique<SecretStoreSinLlavero>();
#endif
}

std::unique_ptr<SecretStore> crearSecretStoreEnMemoria()
{
    return std::make_unique<SecretStoreEnMemoria>();
}

namespace claves {

QString tokenClinica(const QString& clinica_uuid)
{
    return QStringLiteral("clinic/%1/token").arg(clinica_uuid);
}

QString tokenBuzon(const QString& clinica_uuid)
{
    return QStringLiteral("clinic/%1/inbox_token").arg(clinica_uuid);
}

QString tokenPlataforma(const QString& clinica_uuid)
{
    return QStringLiteral("clinic/%1/platform_token").arg(clinica_uuid);
}

QString tokenNodoPortal(const QString& portal_uuid)
{
    return QStringLiteral("portal/%1/node_token").arg(portal_uuid);
}

} // namespace claves

} // namespace fuzzy::core

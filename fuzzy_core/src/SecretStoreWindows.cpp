#include "fuzzy/core/SecretStore.h"

#if defined(Q_OS_WIN)

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincred.h>

#include <QByteArray>
#include <QString>

namespace fuzzy::core {

namespace {

// Administrador de credenciales de Windows: cada clave es una credencial
// genérica con destino `FuzzyCloud/<clave>`. CredWrite/CredRead viven en
// Advapi32, que viene con el sistema; no hay runtime extra que instalar.
constexpr DWORD kTamanoMaximo = CRED_MAX_CREDENTIAL_BLOB_SIZE;

QString destinoDe(const QString& clave)
{
    return QStringLiteral("FuzzyCloud/") + clave;
}

void asignarError(QString* destino, DWORD codigo)
{
    if (destino != nullptr) {
        *destino = QStringLiteral("Administrador de credenciales: error %1").arg(codigo);
    }
}

class SecretStoreCredencialesWindows final : public SecretStore
{
public:
    QString nombreBackend() const override { return QStringLiteral("credenciales-windows"); }
    bool disponible() const override { return true; }

    QString leer(const QString& clave, QString* error) override
    {
        if (clave.isEmpty()) {
            if (error != nullptr) {
                *error = QStringLiteral("clave vacía");
            }
            return {};
        }

        QString destino = destinoDe(clave);
        CREDENTIALW* credencial = nullptr;
        if (!CredReadW(reinterpret_cast<LPCWSTR>(destino.utf16()), CRED_TYPE_GENERIC, 0,
                       &credencial)) {
            const DWORD codigo = GetLastError();
            if (codigo != ERROR_NOT_FOUND) {
                asignarError(error, codigo);
            }
            return {};
        }

        const QString secreto = QString::fromUtf8(
            reinterpret_cast<const char*>(credencial->CredentialBlob),
            static_cast<int>(credencial->CredentialBlobSize));
        CredFree(credencial);
        return secreto;
    }

    bool guardar(const QString& clave, const QString& secreto, QString* error) override
    {
        if (clave.isEmpty()) {
            if (error != nullptr) {
                *error = QStringLiteral("clave vacía");
            }
            return false;
        }

        QByteArray datos = secreto.toUtf8();
        if (static_cast<DWORD>(datos.size()) > kTamanoMaximo) {
            if (error != nullptr) {
                *error = QStringLiteral("el secreto supera el límite del sistema");
            }
            return false;
        }

        QString destino = destinoDe(clave);
        QString usuario = QStringLiteral("fuzzycloud");

        CREDENTIALW credencial{};
        credencial.Type = CRED_TYPE_GENERIC;
        credencial.TargetName = reinterpret_cast<LPWSTR>(destino.data());
        credencial.Comment = nullptr;
        credencial.CredentialBlobSize = static_cast<DWORD>(datos.size());
        credencial.CredentialBlob = reinterpret_cast<LPBYTE>(datos.data());
        credencial.Persist = CRED_PERSIST_LOCAL_MACHINE;
        credencial.UserName = reinterpret_cast<LPWSTR>(usuario.data());

        if (!CredWriteW(&credencial, 0)) {
            asignarError(error, GetLastError());
            return false;
        }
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

        QString destino = destinoDe(clave);
        if (!CredDeleteW(reinterpret_cast<LPCWSTR>(destino.utf16()), CRED_TYPE_GENERIC, 0)) {
            const DWORD codigo = GetLastError();
            if (codigo != ERROR_NOT_FOUND) {
                asignarError(error, codigo);
                return false;
            }
        }
        return true;
    }
};

} // namespace

std::unique_ptr<SecretStore> crearSecretStoreCredencialesWindows()
{
    return std::make_unique<SecretStoreCredencialesWindows>();
}

} // namespace fuzzy::core

#endif

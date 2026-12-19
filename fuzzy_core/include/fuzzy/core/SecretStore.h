#pragma once

#include <QString>

#include <memory>

namespace fuzzy::core {

// Almacén de secretos del nodo (tokens de Turso y del portal).
//
// Las claves son rutas estables (`clinic/<uuid>/token`,
// `clinic/<uuid>/inbox_token`, `clinic/<uuid>/platform_token`,
// `portal/<uuid>/node_token`). El secreto nunca se escribe en la base local,
// en QSettings, en logs ni en archivos planos: si el sistema no ofrece un
// llavero utilizable, `leer` devuelve vacío y `guardar` falla (fallar
// cerrado). El escritorio no debe degradar a disco.
class SecretStore
{
public:
    virtual ~SecretStore() = default;

    // Nombre corto del backend para diagnóstico: `secret-service`,
    // `credenciales-windows`, `memoria`, `ninguno`.
    virtual QString nombreBackend() const = 0;

    // ¿Hay llavero utilizable ahora mismo? Un `false` obliga a la interfaz a
    // explicar el motivo en vez de fingir que guardó.
    virtual bool disponible() const = 0;

    // Devuelve el secreto guardado o QString() si no existe. `error` solo se
    // llena ante un fallo real (llavero bloqueado, sin servicio, …).
    virtual QString leer(const QString& clave, QString* error = nullptr) = 0;

    virtual bool guardar(const QString& clave, const QString& secreto,
                         QString* error = nullptr) = 0;

    // Borrar una clave inexistente es un no-op.
    virtual bool borrar(const QString& clave, QString* error = nullptr) = 0;
};

// Backend real de la plataforma. Nunca devuelve nullptr: en una plataforma sin
// llavero implementado devuelve un almacén cuyo `disponible()` es false y que
// falla cerrado al guardar.
std::unique_ptr<SecretStore> crearSecretStoreDelSistema();

// Backend en memoria: solo para tests. No persiste entre ejecuciones y
// `disponible()` es true.
std::unique_ptr<SecretStore> crearSecretStoreEnMemoria();

// Claves canónicas (evitan erratas entre controladores y tests).
namespace claves {
QString tokenClinica(const QString& clinica_uuid);    // clinic/<uuid>/token
QString tokenBuzon(const QString& clinica_uuid);      // clinic/<uuid>/inbox_token
QString tokenPlataforma(const QString& clinica_uuid); // clinic/<uuid>/platform_token
QString tokenNodoPortal(const QString& portal_uuid);  // portal/<uuid>/node_token
} // namespace claves

} // namespace fuzzy::core

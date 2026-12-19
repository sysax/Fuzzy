#pragma once

#include "fuzzy/core/IQueryExecutor.h"

#include <QString>
#include <QVariantMap>

namespace fuzzy::core {

// Configuración operativa del nodo (migración 0007).
//
// Guarda solo datos no secretos: URL de la base de la clínica, URL del buzón,
// `org` de Turso y `slug` de la sede. Rechaza claves y valores que parezcan
// credenciales: los tokens viven en el llavero (`SecretStore`), nunca en la
// base local, en QSettings ni en logs.
class ConfiguracionStore
{
public:
    explicit ConfiguracionStore(IQueryExecutor& db);

    // ¿Está aplicada la migración 0007?
    bool disponible() const;

    QString leer(const QString& clave, const QString& porDefecto = QString()) const;
    QVariantMap todo() const;

    bool guardar(const QString& clave, const QString& valor, QString* error = nullptr);
    bool borrar(const QString& clave, QString* error = nullptr);

    // Clave aceptable: minúsculas, dígitos, punto, guion y guion bajo, sin
    // nombrar un secreto (`token`, `secret`, `password`, `api_key`, …).
    static bool clavePermitida(const QString& clave);

    // Valor aceptable: sin credenciales embebidas (`authToken=`, `Bearer …`,
    // `usuario:clave@host`). Una URL con token dentro se rechaza entera.
    static bool valorPermitido(const QString& valor);

private:
    IQueryExecutor& db_;
};

} // namespace fuzzy::core

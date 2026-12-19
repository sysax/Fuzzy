#include "fuzzy/core/SecretStore.h"

#if defined(Q_OS_LINUX)

#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDBusObjectPath>
#include <QDBusVariant>
#include <QMap>
#include <QVariantMap>

namespace fuzzy::core {

namespace {

const QString& servicio()
{
    static const QString nombre = QStringLiteral("org.freedesktop.secrets");
    return nombre;
}

const QString& raiz()
{
    static const QString ruta = QStringLiteral("/org/freedesktop/secrets");
    return ruta;
}

const QString& ifazServicio()
{
    static const QString nombre = QStringLiteral("org.freedesktop.Secret.Service");
    return nombre;
}

const QString& ifazColeccion()
{
    static const QString nombre = QStringLiteral("org.freedesktop.Secret.Collection");
    return nombre;
}

const QString& ifazItem()
{
    static const QString nombre = QStringLiteral("org.freedesktop.Secret.Item");
    return nombre;
}

const QString& ifazSesion()
{
    static const QString nombre = QStringLiteral("org.freedesktop.Secret.Session");
    return nombre;
}

constexpr int kTimeoutMs = 10000;

void asignarError(QString* destino, const QString& texto)
{
    if (destino != nullptr) {
        *destino = texto;
    }
}

bool llamar(const QDBusMessage& mensaje, QDBusMessage& respuesta, QString* error)
{
    const QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) {
        asignarError(error, QStringLiteral("no hay bus de sesión D-Bus"));
        return false;
    }
    respuesta = bus.call(mensaje, QDBus::BlockWithGui, kTimeoutMs);
    if (respuesta.type() == QDBusMessage::ErrorMessage) {
        if (respuesta.errorName() == QLatin1String("org.freedesktop.DBus.Error.ServiceUnknown")) {
            asignarError(error, QStringLiteral("no hay llavero disponible en la sesión"));
        } else if (respuesta.errorName()
                   == QLatin1String("org.freedesktop.Secret.Error.IsLocked")) {
            asignarError(error, QStringLiteral("el llavero está bloqueado"));
        } else {
            asignarError(error, QStringLiteral("llavero: %1 (%2)")
                                    .arg(respuesta.errorMessage(), respuesta.errorName()));
        }
        return false;
    }
    return true;
}

QString pathDe(const QVariant& valor)
{
    return valor.value<QDBusObjectPath>().path();
}

bool promptVacio(const QString& path)
{
    return path.isEmpty() || path == QLatin1String("/");
}

// Los nodos del spec usan `/org/freedesktop/secrets/...`; un objeto inválido
// vuelve como `/` y significa que el servicio pide interacción.
bool itemValido(const QString& path)
{
    return !path.isEmpty() && path != QLatin1String("/");
}

QMap<QString, QString> atributosDe(const QString& clave)
{
    QMap<QString, QString> atributos;
    atributos.insert(QStringLiteral("fuzzycloud"), QStringLiteral("1"));
    atributos.insert(QStringLiteral("clave"), clave);
    return atributos;
}

// SearchItems devuelve dos `ao`; se decodifican a mano porque Qt no convierte
// `QList<QDBusObjectPath>` directamente desde un QVariant.
QStringList leerListaDeObjetos(const QDBusArgument& argumento)
{
    QStringList rutas;
    const QDBusArgument& lectura = argumento;
    lectura.beginArray();
    while (!lectura.atEnd()) {
        QDBusObjectPath ruta;
        lectura >> ruta;
        if (!ruta.path().isEmpty()) {
            rutas.append(ruta.path());
        }
    }
    lectura.endArray();
    return rutas;
}

class SecretStoreSecretService final : public SecretStore
{
public:
    SecretStoreSecretService()
    {
        qDBusRegisterMetaType<QMap<QString, QString>>();
    }

    QString nombreBackend() const override { return QStringLiteral("secret-service"); }

    bool disponible() const override
    {
        const QDBusConnection bus = QDBusConnection::sessionBus();
        if (!bus.isConnected()) {
            return false;
        }
        const QDBusConnectionInterface* interfaz = bus.interface();
        if (interfaz == nullptr) {
            return false;
        }
        if (interfaz->isServiceRegistered(servicio()).value()) {
            return true;
        }
        // El servicio puede arrancarse por activación D-Bus (gnome-keyring,
        // KWallet 6, KeePassXC…).
        return interfaz->activatableServiceNames().value().contains(servicio());
    }

    QString leer(const QString& clave, QString* error) override
    {
        if (clave.isEmpty()) {
            asignarError(error, QStringLiteral("clave vacía"));
            return {};
        }
        if (!disponible()) {
            asignarError(error, QStringLiteral("no hay llavero disponible en la sesión"));
            return {};
        }
        QString sesion;
        if (!abrirSesion(sesion, error)) {
            return {};
        }
        QString secreto;
        const bool ok = leerConSesion(clave, sesion, secreto, error);
        cerrarSesion(sesion);
        return ok ? secreto : QString();
    }

    bool guardar(const QString& clave, const QString& secreto, QString* error) override
    {
        if (clave.isEmpty()) {
            asignarError(error, QStringLiteral("clave vacía"));
            return false;
        }
        if (!disponible()) {
            asignarError(error, QStringLiteral("no hay llavero disponible en la sesión"));
            return false;
        }
        QString sesion;
        if (!abrirSesion(sesion, error)) {
            return false;
        }

        bool ok = false;
        QString coleccion;
        if (coleccionPorDefecto(coleccion, error)) {
            QVariantMap propiedades;
            propiedades.insert(QStringLiteral("org.freedesktop.Secret.Item.Label"),
                               QStringLiteral("FuzzyCloud: %1").arg(clave));
            propiedades.insert(QStringLiteral("org.freedesktop.Secret.Item.Attributes"),
                               QVariant::fromValue(atributosDe(clave)));

            QDBusArgument valor;
            valor.beginStructure();
            valor << QDBusObjectPath(sesion) << QByteArray() << secreto.toUtf8()
                  << QStringLiteral("text/plain");
            valor.endStructure();

            QDBusMessage mensaje = QDBusMessage::createMethodCall(
                servicio(), coleccion, ifazColeccion(), QStringLiteral("CreateItem"));
            mensaje << propiedades << QVariant::fromValue(valor) << true;

            QDBusMessage respuesta;
            if (!llamar(mensaje, respuesta, error)) {
                cerrarSesion(sesion);
                return false;
            }
            if (respuesta.arguments().size() < 2) {
                asignarError(error, QStringLiteral("respuesta inesperada del llavero"));
            } else {
                const QString item = pathDe(respuesta.arguments().at(0));
                const QString prompt = pathDe(respuesta.arguments().at(1));
                if (itemValido(item) && promptVacio(prompt)) {
                    ok = true;
                } else {
                    asignarError(error,
                                 QStringLiteral("el llavero pidió desbloqueo; ábrelo e "
                                                "inténtalo de nuevo"));
                }
            }
        }
        cerrarSesion(sesion);
        return ok;
    }

    bool borrar(const QString& clave, QString* error) override
    {
        if (clave.isEmpty()) {
            asignarError(error, QStringLiteral("clave vacía"));
            return false;
        }
        if (!disponible()) {
            asignarError(error, QStringLiteral("no hay llavero disponible en la sesión"));
            return false;
        }
        QString sesion;
        if (!abrirSesion(sesion, error)) {
            return false;
        }

        bool ok = true;
        QStringList abiertos;
        QStringList bloqueados;
        if (!buscar(clave, abiertos, bloqueados, error)) {
            cerrarSesion(sesion);
            return false;
        }
        if (abiertos.isEmpty() && !bloqueados.isEmpty()) {
            asignarError(error, QStringLiteral("el llavero está bloqueado"));
            cerrarSesion(sesion);
            return false;
        }
        for (const QString& item : abiertos) {
            QDBusMessage mensaje = QDBusMessage::createMethodCall(
                servicio(), item, ifazItem(), QStringLiteral("Delete"));
            QDBusMessage respuesta;
            if (!llamar(mensaje, respuesta, error)) {
                ok = false;
                continue;
            }
            const QString prompt =
                respuesta.arguments().isEmpty() ? QString() : pathDe(respuesta.arguments().at(0));
            if (!promptVacio(prompt)) {
                asignarError(error,
                             QStringLiteral("el llavero pidió desbloqueo para borrar"));
                ok = false;
            }
        }
        cerrarSesion(sesion);
        return ok;
    }

private:
    static bool abrirSesion(QString& sesion, QString* error)
    {
        QDBusMessage mensaje = QDBusMessage::createMethodCall(
            servicio(), raiz(), ifazServicio(), QStringLiteral("OpenSession"));
        mensaje << QStringLiteral("plain") << QVariant::fromValue(QDBusVariant(QString()));

        QDBusMessage respuesta;
        if (!llamar(mensaje, respuesta, error)) {
            return false;
        }
        if (respuesta.arguments().size() < 2) {
            asignarError(error, QStringLiteral("respuesta inesperada al abrir la sesión"));
            return false;
        }
        sesion = pathDe(respuesta.arguments().at(1));
        if (sesion.isEmpty() || sesion == QLatin1String("/")) {
            asignarError(error, QStringLiteral("el llavero no abrió una sesión"));
            return false;
        }
        return true;
    }

    static void cerrarSesion(const QString& sesion)
    {
        if (sesion.isEmpty()) {
            return;
        }
        QDBusMessage mensaje = QDBusMessage::createMethodCall(
            servicio(), sesion, ifazSesion(), QStringLiteral("Close"));
        QDBusMessage respuesta;
        QString ignorado;
        llamar(mensaje, respuesta, &ignorado);
    }

    static bool coleccionPorDefecto(QString& coleccion, QString* error)
    {
        QDBusMessage mensaje = QDBusMessage::createMethodCall(
            servicio(), raiz(), ifazServicio(), QStringLiteral("ReadAlias"));
        mensaje << QStringLiteral("default");

        QDBusMessage respuesta;
        if (!llamar(mensaje, respuesta, error)) {
            return false;
        }
        coleccion = respuesta.arguments().isEmpty() ? QString()
                                                    : pathDe(respuesta.arguments().at(0));
        if (!itemValido(coleccion)) {
            asignarError(error,
                         QStringLiteral("el llavero no tiene colección por defecto desbloqueada"));
            return false;
        }
        return true;
    }

    static bool buscar(const QString& clave, QStringList& abiertos, QStringList& bloqueados,
                       QString* error)
    {
        QDBusMessage mensaje = QDBusMessage::createMethodCall(
            servicio(), raiz(), ifazServicio(), QStringLiteral("SearchItems"));
        mensaje << QVariant::fromValue(atributosDe(clave));

        QDBusMessage respuesta;
        if (!llamar(mensaje, respuesta, error)) {
            return false;
        }
        if (respuesta.arguments().size() < 2) {
            asignarError(error, QStringLiteral("respuesta inesperada al buscar en el llavero"));
            return false;
        }
        abiertos = leerListaDeObjetos(respuesta.arguments().at(0).value<QDBusArgument>());
        bloqueados = leerListaDeObjetos(respuesta.arguments().at(1).value<QDBusArgument>());
        return true;
    }

    static bool leerConSesion(const QString& clave, const QString& sesion, QString& secreto,
                              QString* error)
    {
        QStringList abiertos;
        QStringList bloqueados;
        if (!buscar(clave, abiertos, bloqueados, error)) {
            return false;
        }
        if (abiertos.isEmpty()) {
            if (!bloqueados.isEmpty()) {
                asignarError(error, QStringLiteral("el llavero está bloqueado"));
                return false;
            }
            return true; // No existe: vacío y sin error.
        }

        QDBusMessage mensaje = QDBusMessage::createMethodCall(
            servicio(), abiertos.first(), ifazItem(), QStringLiteral("GetSecret"));
        mensaje << QDBusObjectPath(sesion);

        QDBusMessage respuesta;
        if (!llamar(mensaje, respuesta, error)) {
            return false;
        }
        if (respuesta.arguments().isEmpty()) {
            asignarError(error, QStringLiteral("respuesta inesperada al leer el secreto"));
            return false;
        }
        const QDBusArgument argumento = respuesta.arguments().at(0).value<QDBusArgument>();
        QDBusObjectPath sesionRespuesta;
        QByteArray parametros;
        QByteArray valor;
        QString tipo;
        argumento.beginStructure();
        argumento >> sesionRespuesta >> parametros >> valor >> tipo;
        argumento.endStructure();
        if (sesionRespuesta.path() != sesion) {
            asignarError(error, QStringLiteral("el llavero devolvió una sesión distinta"));
            return false;
        }
        secreto = QString::fromUtf8(valor);
        return true;
    }
};

} // namespace

std::unique_ptr<SecretStore> crearSecretStoreSecretService()
{
    return std::make_unique<SecretStoreSecretService>();
}

} // namespace fuzzy::core

#endif

#pragma once

#include "fuzzy/core/IQueryExecutor.h"
#include "fuzzy/core/SecretStore.h"

#include <QDateTime>
#include <QHash>
#include <QObject>
#include <QString>
#include <QTimer>
#include <QVariantList>

#include <functional>
#include <memory>

namespace fuzzy::core {
class PortalBaseStore;
}

namespace fuzzy::desktop {

// Orquesta el nodo conectado (fases 1 y 2 de producción).
//
// Lee la configuración no secreta de la tabla `configuracion` (migración 0007),
// toma los tokens del llavero (`SecretStore`) y ejecuta en orden
// `SyncEngine::sincronizar()` contra la base de la clínica,
// `BuzonService::recolectar()` contra el buzón y, para cada portal activo,
// migración perezosa, `PortalProjector::proyectar()` y
// `SolicitudCitaService::procesar()` contra la base del portal.
//
// Los tokens nunca se guardan en propiedades persistentes ni se registran en
// logs: solo se leen del llavero en el momento de sincronizar y se escriben en
// él cuando el operador los introduce.
class SyncController : public QObject
{
    Q_OBJECT

    Q_PROPERTY(QString estado READ estado NOTIFY estadoCambiado)
    Q_PROPERTY(QString estadoTexto READ estadoTexto NOTIFY estadoCambiado)
    Q_PROPERTY(QString ultimaSync READ ultimaSync NOTIFY estadoCambiado)
    Q_PROPERTY(qint64 ultimaSyncMs READ ultimaSyncMs NOTIFY estadoCambiado)
    Q_PROPERTY(int pendientes READ pendientes NOTIFY estadoCambiado)
    Q_PROPERTY(QString error READ error NOTIFY estadoCambiado)
    Q_PROPERTY(bool sincronizando READ sincronizando NOTIFY estadoCambiado)
    Q_PROPERTY(QVariantList portales READ portales NOTIFY portalesCambiados)

    Q_PROPERTY(bool configurado READ configurado NOTIFY configuracionCambiada)
    Q_PROPERTY(bool puedeEditar READ puedeEditar WRITE setPuedeEditar NOTIFY configuracionCambiada)
    Q_PROPERTY(QString clinicUrl READ clinicUrl NOTIFY configuracionCambiada)
    Q_PROPERTY(QString inboxUrl READ inboxUrl NOTIFY configuracionCambiada)
    Q_PROPERTY(QString org READ org NOTIFY configuracionCambiada)
    Q_PROPERTY(QString slug READ slug NOTIFY configuracionCambiada)
    Q_PROPERTY(bool tokenConfigurado READ tokenConfigurado NOTIFY configuracionCambiada)
    Q_PROPERTY(bool llaveroDisponible READ llaveroDisponible NOTIFY configuracionCambiada)
    Q_PROPERTY(QString nombreLlavero READ nombreLlavero NOTIFY configuracionCambiada)

    Q_PROPERTY(QString pruebaResultado READ pruebaResultado NOTIFY pruebaCambiada)
    Q_PROPERTY(bool pruebaOk READ pruebaOk NOTIFY pruebaCambiada)

    // Contadores para el panel.
    Q_PROPERTY(int altasRecolectadas READ altasRecolectadas NOTIFY estadoCambiado)
    Q_PROPERTY(int solicitudesPendientes READ solicitudesPendientes NOTIFY estadoCambiado)
    Q_PROPERTY(int solicitudesProcesadas READ solicitudesProcesadas NOTIFY estadoCambiado)

public:
    // Fábrica de ejecutores remotos: en producción construye un
    // `TursoHttpExecutor`; los tests inyectan SQLite o un ejecutor que falla.
    using FabricaEjecutor = std::function<std::unique_ptr<fuzzy::core::IQueryExecutor>(
        const QString& url, const QString& token, const QString& org)>;

    SyncController(fuzzy::core::IQueryExecutor& local, fuzzy::core::SecretStore& secretos,
                   fuzzy::core::PortalBaseStore* bases = nullptr,
                   FabricaEjecutor fabrica = {}, QObject* parent = nullptr);

    QString estado() const { return estado_; }
    QString estadoTexto() const;
    QString ultimaSync() const;
    qint64 ultimaSyncMs() const { return ultimaSyncMs_; }
    int pendientes() const { return pendientes_; }
    QString error() const { return error_; }
    bool sincronizando() const { return sincronizando_; }

    bool configurado() const;
    bool puedeEditar() const { return puedeEditar_; }
    QString clinicUrl() const { return clinicUrl_; }
    QString inboxUrl() const { return inboxUrl_; }
    QString org() const { return org_; }
    QString slug() const { return slug_; }
    bool tokenConfigurado() const { return tokenConfigurado_; }
    bool llaveroDisponible() const { return llaveroDisponible_; }
    QString nombreLlavero() const { return nombreLlavero_; }

    QString pruebaResultado() const { return pruebaResultado_; }
    bool pruebaOk() const { return pruebaOk_; }

    int altasRecolectadas() const { return altasRecolectadas_; }
    int solicitudesPendientes() const { return solicitudesPendientes_; }
    int solicitudesProcesadas() const { return solicitudesProcesadas_; }

    // Estado por portal: uuid, cliente, url, estado, ultimaProyeccion,
    // solicitudesPendientes, solicitudesProcesadas, filasProyectadas y error.
    QVariantList portales() const { return portales_; }

    // Solo un Admin puede cambiar la configuración; el resto ve el estado.
    void setPuedeEditar(bool permitir);

    // Periodo del temporizador automático (60 s en producción).
    void setIntervaloMs(int ms) { timer_.setInterval(ms); }

    Q_INVOKABLE void cargar();
    Q_INVOKABLE void iniciar();
    Q_INVOKABLE void detener();
    Q_INVOKABLE void guardarConfiguracion(const QString& clinicUrl, const QString& inboxUrl,
                                          const QString& org, const QString& slug);
    Q_INVOKABLE void guardarToken(const QString& token);
    Q_INVOKABLE void borrarToken();
    Q_INVOKABLE void probarConexion();
    Q_INVOKABLE void sincronizarAhora();

    // Proyecta un portal concreto y procesa sus solicitudes sin esperar al
    // ciclo completo. Revocar exige rol Admin y borra el token del nodo.
    Q_INVOKABLE void proyectarAhora(const QString& portalUuid);
    Q_INVOKABLE void revocarPortal(const QString& portalUuid);

    // Normaliza una URL de Turso a `libsql://<host>` (acepta `https://` y
    // `turso://`). Devuelve vacío si no es una URL válida sin credenciales.
    static QString normalizarUrl(const QString& url);

signals:
    void estadoCambiado();
    void configuracionCambiada();
    void pruebaCambiada();
    void portalesCambiados();

    // Se emite al terminar una sincronización completa para que el panel
    // recargue sus contadores.
    void sincronizado(int altas);

private:
    struct ResultadoPortal
    {
        QString portal_uuid;
        bool ok = false;
        int filas = 0;
        int procesadas = 0;
        QString error;
    };

    void refrescarConfiguracion();
    void refrescarContadores();
    void recargarTokenConfigurado();
    QString clinicaUuid() const;
    bool requiereEdicion();
    void asignarEstado(const QString& estado, const QString& error);
    void sondearRemoto(fuzzy::core::IQueryExecutor& ejecutor, bool& ok, QString& estado,
                       QString& error) const;
    std::unique_ptr<fuzzy::core::IQueryExecutor> crearEjecutor(const QString& url,
                                                               const QString& token);
    ResultadoPortal procesarPortal(const QString& portal_uuid, qint64 ahora);
    QList<ResultadoPortal> procesarPortalesActivos(qint64 ahora);

    fuzzy::core::IQueryExecutor& local_;
    fuzzy::core::SecretStore& secretos_;
    fuzzy::core::PortalBaseStore* bases_ = nullptr;
    FabricaEjecutor fabrica_;
    QTimer timer_;

    QString clinicUrl_;
    QString inboxUrl_;
    QString org_;
    QString slug_;
    bool tokenConfigurado_ = false;
    bool llaveroDisponible_ = false;
    QString nombreLlavero_;

    QString estado_ = QStringLiteral("sin_configurar");
    QString error_;
    qint64 ultimaSyncMs_ = 0;
    int pendientes_ = 0;
    bool sincronizando_ = false;

    QString pruebaResultado_;
    bool pruebaOk_ = false;

    int altasRecolectadas_ = 0;
    int solicitudesPendientes_ = 0;
    int solicitudesProcesadas_ = 0;
    bool puedeEditar_ = false;

    QVariantList portales_;
    QHash<QString, QString> errorPortales_;
    QHash<QString, int> filasPortales_;
    QHash<QString, int> procesadasPortales_;
};

} // namespace fuzzy::desktop

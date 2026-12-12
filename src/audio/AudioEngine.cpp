#include "AudioEngine.h"
#include "AudioEngineWorker.h"
#include "../library/LibraryManager.h"
#include "../model/LyricModel.h"
#include "../core/PathManager.h"

#include <QDebug>
#include <QFileInfo>
#include <QDir>
#include <QRandomGenerator>
#include <QSettings>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QTextStream>
#include <QRegularExpression>
#include <cmath>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

// ============================================================================
// AudioEngineWorker Implementation (Native Worker Thread)
// ============================================================================

AudioEngineWorker::AudioEngineWorker(QObject *parent)
    : QObject(parent)
{
    static const float EQ_FREQS[10] = {
        31.25f, 62.5f, 125.0f, 250.0f, 500.0f, 1000.0f, 2000.0f, 4000.0f, 8000.0f, 16000.0f
    };
    for (int i = 0; i < 10; ++i) {
        m_eqBandParams[i].frequency = EQ_FREQS[i];
        m_eqBandParams[i].gain = 0.0f;
        m_eqBandParams[i].q = 1.414f;
        m_eqBandParams[i].bypass = false;
    }
}

AudioEngineWorker::~AudioEngineWorker()
{
    shutdown();
}

void AudioEngineWorker::initialize()
{
    qDebug() << "[AudioEngineWorker] Initializing on native thread:" << QThread::currentThread();
    bool ok = initAudioOutput();
    m_initialized = ok;

    m_tickTimer = new QTimer(this);
    m_tickTimer->setInterval(66); // 15Hz throttle for smooth progress and zero queue flooding
    connect(m_tickTimer, &QTimer::timeout, this, &AudioEngineWorker::onTick);

    emit initialized(ok);
}

bool AudioEngineWorker::initAudioOutput()
{
    // Initialize standard BASS output (-1 = default device)
    BASS_SetConfig(BASS_CONFIG_DEV_DEFAULT, 1);
    if (!BASS_Init(-1, 44100, 0, nullptr, nullptr)) {
        int err = BASS_ErrorGetCode();
        if (err != BASS_ERROR_ALREADY) {
            emit errorOccurred(QString("BASS_Init failed with error code: %1").arg(err));
            return false;
        }
    }

    // Load FLAC plugin
#if defined(_WIN32)
    m_flacPlugin = BASS_PluginLoad("bassflac.dll", 0);
#else
    m_flacPlugin = BASS_PluginLoad("libbassflac.so", 0);
#endif
    if (!m_flacPlugin) {
        qWarning() << "[AudioEngineWorker] BASS_PluginLoad flac plugin returned 0. Built-in formats only.";
    }

#if defined(_WIN32)
    // Since we use standard BASS output, it handles shared mode via WASAPI natively on Windows
    qDebug() << "[AudioEngineWorker] BASS initialized successfully in Windows WASAPI Shared Mode.";
#else
    // On Linux, standard BASS output automatically interfaces with ALSA / PulseAudio
    qDebug() << "[AudioEngineWorker] BASS initialized successfully with Linux ALSA/PulseAudio output.";
#endif

    // Detect actual default audio output device
    enumerateDevices();
    BASS_DEVICEINFO devInfo;
    QString selectedName;
    for (int d = 1; BASS_GetDeviceInfo(d, &devInfo); ++d) {
        if ((devInfo.flags & BASS_DEVICE_DEFAULT) && (devInfo.flags & BASS_DEVICE_ENABLED)) {
            QString name = QString::fromUtf8(devInfo.name);
            if (name != "Default") {
                selectedName = name;
                break;
            }
        }
    }
    if (selectedName.isEmpty()) {
        for (int d = 1; BASS_GetDeviceInfo(d, &devInfo); ++d) {
            if ((devInfo.flags & BASS_DEVICE_DEFAULTCOM) && (devInfo.flags & BASS_DEVICE_ENABLED)) {
                selectedName = QString::fromUtf8(devInfo.name);
                break;
            }
        }
    }
    if (!selectedName.isEmpty()) {
        qDebug() << "[AudioEngineWorker] Default Audio Device detected:" << selectedName;
        emit deviceDetected(selectedName);
    }
    
    emit exclusiveStatusChanged(m_isExclusive);
    return true;
}

void AudioEngineWorker::enumerateDevices()
{
    QStringList names;
    QStringList keys;
    BASS_DEVICEINFO devInfo;
    for (int d = 1; BASS_GetDeviceInfo(d, &devInfo); ++d) {
        if (!(devInfo.flags & BASS_DEVICE_ENABLED)) {
            continue;
        }
        QString name = QString::fromUtf8(devInfo.name);
        if (name.isEmpty() || name == QStringLiteral("Default")) {
            continue;
        }
        names.append(name);
        keys.append(QString::number(d));
    }
    qDebug() << "[AudioEngineWorker] Output devices enumerated:" << names.size() << names;
    emit deviceListChanged(names, keys);
}

void AudioEngineWorker::shutdown()
{
    if (!m_initialized) return;
    m_initialized = false;

    stop();

    if (m_tickTimer) {
        m_tickTimer->stop();
    }

    if (m_flacPlugin) {
        BASS_PluginFree(m_flacPlugin);
        m_flacPlugin = 0;
    }

    BASS_Free();
    qDebug() << "[AudioEngineWorker] Audio engine shutdown complete.";
}

void AudioEngineWorker::freeCurrentStream()
{
    if (m_decodeStream) {
        if (m_eqDsp) {
            BASS_ChannelRemoveDSP(m_decodeStream, m_eqDsp);
            m_eqDsp = 0;
        }
        BASS_StreamFree(m_decodeStream);
        m_decodeStream = 0;
    }
}

void AudioEngineWorker::play(const QString &filePath)
{
    if (filePath.isEmpty()) return;

    m_currentPath = filePath;

    // Cleanly stop and free any existing audio session
    freeCurrentStream();

    // Create decode stream
    DWORD flags = BASS_SAMPLE_FLOAT;
#if defined(Q_OS_WIN)
    m_decodeStream = BASS_StreamCreateFile(FALSE, filePath.toStdWString().c_str(), 0, 0, flags | BASS_UNICODE);
#else
    m_decodeStream = BASS_StreamCreateFile(FALSE, filePath.toUtf8().constData(), 0, 0, flags);
#endif

    if (!m_decodeStream) {
        int err = BASS_ErrorGetCode();
        QString msg = QString("Failed to open audio file: %1 (BASS Error %2)").arg(filePath).arg(err);
        qWarning() << "[AudioEngineWorker]" << msg;
        emit errorOccurred(msg);
        emit stateChanged(0);
        return;
    }

    // Get channel properties
    BASS_CHANNELINFO chInfo;
    BASS_ChannelGetInfo(m_decodeStream, &chInfo);

    // Get duration
    QWORD lenBytes = BASS_ChannelGetLength(m_decodeStream, BASS_POS_BYTE);
    double lenSeconds = BASS_ChannelBytes2Seconds(m_decodeStream, lenBytes);
    m_currentDurationMs = static_cast<qint64>(std::max(0.0, lenSeconds * 1000.0));
    emit durationUpdated(m_currentDurationMs);

    int sampleRate = chInfo.freq;
    int channels = chInfo.chans;
    int bitDepth = chInfo.origres > 0 ? chInfo.origres : ((chInfo.flags & BASS_SAMPLE_FLOAT) ? 24 : 16);
    qint64 fileSize = QFileInfo(filePath).size();
    int bitrate = (lenSeconds > 0) ? static_cast<int>((fileSize * 8) / (lenSeconds * 1000.0)) : 0;

    QString encoderTool;

    // Check stream Vorbis and APE tags for embedded lyrics and encoder tool
    const char *oggTags = (const char *)BASS_ChannelGetTags(m_decodeStream, BASS_TAG_OGG);
    if (oggTags) {
        while (*oggTags) {
            QString comment = QString::fromUtf8(oggTags);
            int eq = comment.indexOf('=');
            if (eq > 0) {
                QString key = comment.left(eq).trimmed().toUpper();
                if (key == "LYRICS" || key == "UNSYNCEDLYRICS" || key == "SYNCED LYRICS" || key == "LYRIC" || key == "UNSYNCED LYRICS") {
                    QString val = comment.mid(eq + 1).trimmed();
                    if (!val.isEmpty()) {
                        emit embeddedLyricsFound(val);
                    }
                } else if (encoderTool.isEmpty() && (key == "ENCODER" || key == "TOOL" || key == "ENCODEDBY" || key == "ENCODER_TOOL" || key == "WRITING APP")) {
                    encoderTool = comment.mid(eq + 1).trimmed();
                }
            }
            oggTags += strlen(oggTags) + 1;
        }
    }

    const char *apeTags = (const char *)BASS_ChannelGetTags(m_decodeStream, BASS_TAG_APE);
    if (apeTags) {
        while (*apeTags) {
            QString comment = QString::fromUtf8(apeTags);
            int eq = comment.indexOf('=');
            if (eq > 0) {
                QString key = comment.left(eq).trimmed().toUpper();
                if (key == "LYRICS" || key == "UNSYNCEDLYRICS" || key == "SYNCED LYRICS" || key == "LYRIC") {
                    QString val = comment.mid(eq + 1).trimmed();
                    if (!val.isEmpty()) {
                        emit embeddedLyricsFound(val);
                    }
                } else if (encoderTool.isEmpty() && (key == "ENCODER" || key == "TOOL" || key == "ENCODEDBY")) {
                    encoderTool = comment.mid(eq + 1).trimmed();
                }
            }
            apeTags += strlen(apeTags) + 1;
        }
    }

    // Apply stream volume
    BASS_ChannelSetAttribute(m_decodeStream, BASS_ATTRIB_VOL, m_volume);

    m_eosTriggered = false;

    // Set BASS_SYNC_END callback for immediate EOS notification
    BASS_ChannelSetSync(m_decodeStream, BASS_SYNC_END | BASS_SYNC_ONETIME, 0, [](HSYNC, DWORD, DWORD, void *user) {
        auto *worker = static_cast<AudioEngineWorker*>(user);
        QMetaObject::invokeMethod(worker, "onEosDetected", Qt::QueuedConnection);
    }, this);

    // Initialize and attach Equalizer Biquad DSP
    m_currentSampleRate = static_cast<float>(sampleRate);
    m_currentChannels = channels;
    recalculateEqFilters();
    m_eqDsp = BASS_ChannelSetDSP(m_decodeStream, equalizerDspCallback, this, 0);

    // Play using standard BASS channel
    if (!BASS_ChannelPlay(m_decodeStream, FALSE)) {
        int err = BASS_ErrorGetCode();
        QString msg = QString("BASS_ChannelPlay failed with error code: %1").arg(err);
        qWarning() << "[AudioEngineWorker]" << msg;
        emit errorOccurred(msg);
        freeCurrentStream();
        emit stateChanged(0);
        return;
    }

    // Query real device latency from BASS
    BASS_INFO info;
    int latencyMs = 0;
    if (BASS_GetInfo(&info)) {
        latencyMs = info.latency;
    }
    emit streamInfoUpdated(sampleRate, channels, bitDepth, bitrate, latencyMs, encoderTool);

    // Refresh current output device name
    BASS_DEVICEINFO activeDevInfo;
    for (int d = 1; BASS_GetDeviceInfo(d, &activeDevInfo); ++d) {
        if ((activeDevInfo.flags & BASS_DEVICE_DEFAULT) && (activeDevInfo.flags & BASS_DEVICE_ENABLED)) {
            QString name = QString::fromUtf8(activeDevInfo.name);
            if (name != "Default") {
                emit deviceDetected(name);
                break;
            }
        }
    }

    if (m_tickTimer) {
        m_tickTimer->start();
    }
    emit stateChanged(1); // Playing
}

void AudioEngineWorker::onEosDetected()
{
    if (m_eosTriggered) return;
    m_eosTriggered = true;
    if (m_tickTimer) {
        m_tickTimer->stop();
    }
    emit trackEnded();
}

void AudioEngineWorker::pause()
{
    if (m_decodeStream) BASS_ChannelPause(m_decodeStream);
    if (m_tickTimer) {
        m_tickTimer->stop();
    }
    emit stateChanged(2); // Paused
}

void AudioEngineWorker::resume()
{
    if (m_decodeStream) {
        BASS_ChannelPlay(m_decodeStream, FALSE);
        if (m_tickTimer) {
            m_tickTimer->start();
        }
        emit stateChanged(1); // Playing
    }
}

void AudioEngineWorker::stop()
{
    if (m_tickTimer) {
        m_tickTimer->stop();
    }
    freeCurrentStream();
    emit stateChanged(0); // Stopped
}

void AudioEngineWorker::seek(qint64 positionMs)
{
    if (!m_decodeStream) return;

    if (positionMs < m_currentDurationMs) {
        m_eosTriggered = false;
    }

    double posSec = static_cast<double>(positionMs) / 1000.0;
    QWORD posBytes = BASS_ChannelSeconds2Bytes(m_decodeStream, posSec);
    BASS_ChannelSetPosition(m_decodeStream, posBytes, BASS_POS_BYTE);
    emit positionUpdated(positionMs);
}

void AudioEngineWorker::setVolume(float volume)
{
    m_volume = std::clamp(volume, 0.0f, 1.0f);
    if (m_decodeStream) {
        BASS_ChannelSetAttribute(m_decodeStream, BASS_ATTRIB_VOL, m_volume);
    }
}

void AudioEngineWorker::setExclusive(bool exclusive)
{
#if defined(_WIN32)
    m_isExclusive = exclusive;
#else
    m_isExclusive = false;
    qDebug() << "[AudioEngineWorker] WASAPI Exclusive mode is Windows-only. Falling back to default on Linux.";
#endif
    emit exclusiveStatusChanged(m_isExclusive);
}

void AudioEngineWorker::setWindowActive(bool active)
{
    if (m_windowActive == active) return;
    m_windowActive = active;
    if (m_tickTimer) {
        m_tickTimer->setInterval(m_windowActive ? 66 : 1000);
        if (m_windowActive && m_decodeStream && BASS_ChannelIsActive(m_decodeStream) == BASS_ACTIVE_PLAYING) {
            onTick();
        }
    }
}

void AudioEngineWorker::onTick()
{
    if (!m_decodeStream) return;

    QWORD posBytes = BASS_ChannelGetPosition(m_decodeStream, BASS_POS_BYTE);
    double posSec = BASS_ChannelBytes2Seconds(m_decodeStream, posBytes);
    qint64 posMs = static_cast<qint64>(std::max(0.0, posSec * 1000.0));
    emit positionUpdated(posMs);

    // Check if reached end of stream
    DWORD act = BASS_ChannelIsActive(m_decodeStream);
    if ((m_currentDurationMs > 0 && posMs >= m_currentDurationMs) || act == BASS_ACTIVE_STOPPED) {
        onEosDetected();
    }
}

void CALLBACK AudioEngineWorker::equalizerDspCallback(HDSP handle, DWORD channel, void *buffer, DWORD length, void *user)
{
    Q_UNUSED(handle);
    Q_UNUSED(channel);
    auto *worker = static_cast<AudioEngineWorker*>(user);
    if (!worker || !buffer || length == 0) return;
    worker->processEqDsp(static_cast<float*>(buffer), length / sizeof(float));
}

void AudioEngineWorker::processEqDsp(float *data, size_t sampleCount)
{
    if (!data || sampleCount == 0) return;

    EqFilterCoeffs activeCoeffs[10];
    float preamp;
    bool eqActive;
    int channels = m_currentChannels > 0 ? m_currentChannels : 2;

    {
        std::lock_guard<std::mutex> lock(m_eqMutex);
        eqActive = m_eqEnabled;
        preamp = m_eqPreampLinear;
        std::memcpy(activeCoeffs, m_eqCoeffs, sizeof(activeCoeffs));
    }

    if (!eqActive) return;

    for (size_t i = 0; i < sampleCount; ++i) {
        int ch = static_cast<int>(i % channels);
        int idx = (ch < 2) ? ch : 0;
        float s = data[i] * preamp;

        for (int b = 0; b < 10; ++b) {
            const EqFilterCoeffs &c = activeCoeffs[b];
            EqFilterState &st = m_filterState[b];
            float out = c.b0 * s + c.b1 * st.x1[idx] + c.b2 * st.x2[idx] - c.a1 * st.y1[idx] - c.a2 * st.y2[idx];

            // Anti-NaN / Infinity driver lockup protection
            if (std::isnan(out) || std::isinf(out)) {
                out = 0.0f;
                st.reset();
            }

            st.x2[idx] = st.x1[idx];
            st.x1[idx] = s;
            st.y2[idx] = st.y1[idx];
            st.y1[idx] = out;
            s = out;
        }
        data[i] = std::clamp(s, -1.0f, 1.0f);
    }
}

void AudioEngineWorker::recalculateEqFilters()
{
    float sr = (m_currentSampleRate > 0.0f) ? m_currentSampleRate : 44100.0f;
    EqFilterCoeffs newCoeffs[10];
    for (int i = 0; i < 10; ++i) {
        const EqBandParams &bp = m_eqBandParams[i];
        // A bypassed band keeps its slot in the chain but is neutral (pass-through).
        if (bp.bypass || std::abs(bp.gain) < 0.05f) {
            newCoeffs[i] = EqFilterCoeffs::calculate(sr, bp.frequency, 0.0f, bp.q);
        } else {
            newCoeffs[i] = EqFilterCoeffs::calculate(sr, bp.frequency, bp.gain, bp.q);
        }
    }
    float newPreamp = std::pow(10.0f, std::clamp(m_eqPreampDb, -12.0f, 12.0f) / 20.0f);

    {
        std::lock_guard<std::mutex> lock(m_eqMutex);
        std::memcpy(m_eqCoeffs, newCoeffs, sizeof(newCoeffs));
        m_eqPreampLinear = newPreamp;
    }
}

void AudioEngineWorker::setEqEnabled(bool enabled)
{
    {
        std::lock_guard<std::mutex> lock(m_eqMutex);
        m_eqEnabled = enabled;
    }
    if (!enabled) {
        for (int i = 0; i < 10; ++i) {
            m_filterState[i].reset();
        }
    }
}

void AudioEngineWorker::setEqPreamp(float preampDb)
{
    float newPreamp = std::pow(10.0f, std::clamp(preampDb, -12.0f, 12.0f) / 20.0f);
    std::lock_guard<std::mutex> lock(m_eqMutex);
    m_eqPreampDb = preampDb;
    m_eqPreampLinear = newPreamp;
}

void AudioEngineWorker::setEqBands(const QList<float> &bands)
{
    for (int i = 0; i < 10 && i < bands.size(); ++i) {
        m_eqBandParams[i].gain = bands[i];
    }
    recalculateEqFilters();
}

void AudioEngineWorker::setEqBand(int index, float gainDb)
{
    if (index >= 0 && index < 10) {
        m_eqBandParams[index].gain = gainDb;
        recalculateEqFilters();
    }
}

void AudioEngineWorker::setEqBandFrequency(int index, float frequency)
{
    if (index >= 0 && index < 10) {
        m_eqBandParams[index].frequency = std::clamp(frequency, 20.0f, 20000.0f);
        recalculateEqFilters();
    }
}

void AudioEngineWorker::setEqBandQ(int index, float q)
{
    if (index >= 0 && index < 10) {
        m_eqBandParams[index].q = std::clamp(q, 0.1f, 10.0f);
        recalculateEqFilters();
    }
}

void AudioEngineWorker::setEqBandBypass(int index, bool bypass)
{
    if (index >= 0 && index < 10) {
        m_eqBandParams[index].bypass = bypass;
        recalculateEqFilters();
    }
}

void AudioEngineWorker::setEqBandParams(int index, const EqBandParams &params)
{
    if (index >= 0 && index < 10) {
        m_eqBandParams[index] = params;
        m_eqBandParams[index].frequency = std::clamp(params.frequency, 20.0f, 20000.0f);
        m_eqBandParams[index].gain = std::clamp(params.gain, -12.0f, 12.0f);
        m_eqBandParams[index].q = std::clamp(params.q, 0.1f, 10.0f);
        recalculateEqFilters();
    }
}

void AudioEngineWorker::dumpEqParams()
{
    EqBandParams params[10];
    EqFilterCoeffs coeffs[10];
    float preampLinear;
    bool enabled;
    {
        std::lock_guard<std::mutex> lock(m_eqMutex);
        for (int i = 0; i < 10; ++i) {
            params[i] = m_eqBandParams[i];
            coeffs[i] = m_eqCoeffs[i];
        }
        preampLinear = m_eqPreampLinear;
        enabled = m_eqEnabled;
    }
    qDebug() << "[AudioEngineWorker][EQ-DUMP] enabled=" << enabled
             << "preampDb=" << m_eqPreampDb
             << "preampLinear=" << preampLinear
             << "sampleRate=" << m_currentSampleRate;
    for (int i = 0; i < 10; ++i) {
        qDebug() << "[AudioEngineWorker][EQ-DUMP] band" << i
                 << "freq=" << params[i].frequency
                 << "gain=" << params[i].gain
                 << "q=" << params[i].q
                 << "bypass=" << (params[i].bypass ? "true" : "false")
                 << "coeff[b0,b1,b2,a1,a2]="
                 << coeffs[i].b0 << coeffs[i].b1 << coeffs[i].b2
                 << coeffs[i].a1 << coeffs[i].a2;
    }
}

// ============================================================================
// AudioEngine Singleton Facade Implementation (Main Thread)
// ============================================================================

AudioEngine *AudioEngine::s_instance = nullptr;

AudioEngine* AudioEngine::instance()
{
    if (!s_instance) {
        s_instance = new AudioEngine();
    }
    return s_instance;
}

AudioEngine::AudioEngine(QObject *parent)
    : QObject(parent)
{
    m_lyricsModel = new LyricModel(this);
    m_queueModel = new TrackModel(this);
    m_playedModel = new TrackModel(this);
    m_nextModel = new TrackModel(this);
    m_worker = new AudioEngineWorker();
    m_worker->moveToThread(&m_workerThread);

    // Connect lifecycle signals
    connect(&m_workerThread, &QThread::started, m_worker, &AudioEngineWorker::initialize);
    connect(m_worker, &AudioEngineWorker::initialized, this, [this](bool ok) {
        m_engineInitialized = ok;
    }, Qt::QueuedConnection);

    // Connect control requests from facade to worker (Queued across threads)
    connect(this, &AudioEngine::requestPlay, m_worker, &AudioEngineWorker::play, Qt::QueuedConnection);
    connect(this, &AudioEngine::requestPause, m_worker, &AudioEngineWorker::pause, Qt::QueuedConnection);
    connect(this, &AudioEngine::requestResume, m_worker, &AudioEngineWorker::resume, Qt::QueuedConnection);
    connect(this, &AudioEngine::requestStop, m_worker, &AudioEngineWorker::stop, Qt::QueuedConnection);
    connect(this, &AudioEngine::requestSeek, m_worker, &AudioEngineWorker::seek, Qt::QueuedConnection);
    connect(this, &AudioEngine::requestSetVolume, m_worker, &AudioEngineWorker::setVolume, Qt::QueuedConnection);
    connect(this, &AudioEngine::requestSetExclusive, m_worker, &AudioEngineWorker::setExclusive, Qt::QueuedConnection);
    connect(this, &AudioEngine::requestShutdown, m_worker, &AudioEngineWorker::shutdown, Qt::QueuedConnection);

    if (qApp) {
        qApp->installNativeEventFilter(this);
        connect(qApp, &QCoreApplication::aboutToQuit, this, [this]() {
            if (m_workerThread.isRunning()) {
                emit requestShutdown();
                m_workerThread.quit();
                m_workerThread.wait(2000);
            }
        });
    }

    // Connect embedded lyrics found in audio stream
    connect(m_worker, &AudioEngineWorker::embeddedLyricsFound, this, [this](const QString &lrc) {
        if (m_lyricsModel && !m_lyricsModel->hasLyrics()) {
            m_lyricsModel->loadLrcContent(lrc);
        }
    }, Qt::QueuedConnection);

    // Connect feedback signals from worker to facade
    connect(m_worker, &AudioEngineWorker::stateChanged, this, [this](int state) {
        auto newState = static_cast<PlaybackState>(state);
        if (m_playbackState != newState) {
            m_playbackState = newState;
            emit playbackStateChanged(m_playbackState);
        }
    }, Qt::QueuedConnection);

    connect(m_worker, &AudioEngineWorker::positionUpdated, this, [this](qint64 pos) {
        if (!m_windowActive && std::abs(pos - m_positionMs) < 1000 && pos < m_durationMs - 2000) {
            return;
        }
        if (m_positionMs != pos) {
            m_positionMs = pos;
            emit positionChanged(m_positionMs);
        }
        if (m_lyricsModel && (m_windowActive || std::abs(pos - m_lastLyricUpdatePos) >= 1000)) {
            m_lyricsModel->updatePosition(pos);
            m_lastLyricUpdatePos = pos;
        }
    }, Qt::QueuedConnection);

    connect(m_worker, &AudioEngineWorker::durationUpdated, this, [this](qint64 dur) {
        if (m_durationMs != dur) {
            m_durationMs = dur;
            emit durationChanged(m_durationMs);
        }
    }, Qt::QueuedConnection);

    connect(m_worker, &AudioEngineWorker::deviceDetected, this, [this](const QString &name) {
        m_defaultDeviceName = name;
        if (m_deviceName != name) {
            m_deviceName = name;
            emit deviceChanged(m_deviceName);
        }
        // On first detection, anchor the selected device to the system default
        // and load that device's stored EQ config (or base defaults).
        if (m_selectedDevice.isEmpty()) {
            m_selectedDevice = name;
            emit selectedDeviceChanged(m_selectedDevice);
            loadEqSettings();
        }
    }, Qt::QueuedConnection);

    connect(m_worker, &AudioEngineWorker::deviceListChanged, this, &AudioEngine::onDeviceListChanged, Qt::QueuedConnection);

    connect(m_worker, &AudioEngineWorker::exclusiveStatusChanged, this, [this](bool excl) {
        if (m_isExclusive != excl) {
            m_isExclusive = excl;
            emit exclusiveModeChanged(m_isExclusive);
        }
    }, Qt::QueuedConnection);

    connect(m_worker, &AudioEngineWorker::streamInfoUpdated, this, [this](int sampleRate, int channels, int bitDepth, int bitrate, int latencyMs, const QString &tool) {
        if (sampleRate > 0) m_currentSampleRate = sampleRate;
        if (channels > 0) m_currentChannels = channels;
        if (bitDepth > 0) m_currentBitDepth = bitDepth;
        if (bitrate > 0) m_currentBitrate = bitrate;
        if (latencyMs >= 0) m_currentLatencyMs = latencyMs;
        if (!tool.isEmpty()) {
            m_currentTool = tool;
        }
        emit currentMetadataChanged();
    }, Qt::QueuedConnection);

    connect(m_worker, &AudioEngineWorker::trackEnded, this, &AudioEngine::handleTrackEnded, Qt::QueuedConnection);

    connect(m_worker, &AudioEngineWorker::errorOccurred, this, &AudioEngine::errorOccurred, Qt::QueuedConnection);

    // Keep sub-queue models (playedModel & nextModel) always in sync whenever currentIndex changes
    connect(this, &AudioEngine::currentIndexChanged, this, [this](int) {
        updateSubQueueModels();
    });

    // Connect Equalizer signals
    connect(this, &AudioEngine::requestSetEqEnabled, m_worker, &AudioEngineWorker::setEqEnabled, Qt::QueuedConnection);
    connect(this, &AudioEngine::requestSetEqPreamp, m_worker, &AudioEngineWorker::setEqPreamp, Qt::QueuedConnection);
    connect(this, &AudioEngine::requestSetEqBands, m_worker, &AudioEngineWorker::setEqBands, Qt::QueuedConnection);
    connect(this, &AudioEngine::requestSetEqBand, m_worker, &AudioEngineWorker::setEqBand, Qt::QueuedConnection);
    connect(this, &AudioEngine::requestSetEqBandFrequency, m_worker, &AudioEngineWorker::setEqBandFrequency, Qt::QueuedConnection);
    connect(this, &AudioEngine::requestSetEqBandQ, m_worker, &AudioEngineWorker::setEqBandQ, Qt::QueuedConnection);
    connect(this, &AudioEngine::requestSetEqBandBypass, m_worker, &AudioEngineWorker::setEqBandBypass, Qt::QueuedConnection);
    connect(this, &AudioEngine::requestDumpEqParams, m_worker, &AudioEngineWorker::dumpEqParams, Qt::QueuedConnection);
    connect(this, &AudioEngine::requestSetWindowActive, m_worker, &AudioEngineWorker::setWindowActive, Qt::QueuedConnection);
    connect(this, &AudioEngine::requestEnumerateDevices, m_worker, &AudioEngineWorker::enumerateDevices, Qt::QueuedConnection);

    // Install native event filter to detect device changes (WM_DEVICECHANGE)
    // for unplug fallback handling.

    // Initialize 10 EQ bands and load persisted settings
    m_eqBands.reserve(10);
    m_eqBandFreqs.reserve(10);
    m_eqBandQs.reserve(10);
    m_eqBandBypass.reserve(10);
    static const float DEFAULT_EQ_FREQS[10] = {
        31.25f, 62.5f, 125.0f, 250.0f, 500.0f, 1000.0f, 2000.0f, 4000.0f, 8000.0f, 16000.0f
    };
    for (int i = 0; i < 10; ++i) {
        m_eqBands.append(0.0f);
        m_eqBandFreqs.append(DEFAULT_EQ_FREQS[i]);
        m_eqBandQs.append(1.414f);
        m_eqBandBypass.append(false);
    }
    loadEqSettings();

    // Native worker thread start is deferred to prewarm() or play()
    // eliminating audio driver enumeration from the cold boot path
}

void AudioEngine::prewarm()
{
    if (m_isPrewarmed || m_workerThread.isRunning()) return;
    m_isPrewarmed = true;
    m_workerThread.start(QThread::TimeCriticalPriority);
}

bool AudioEngine::waitForInitialization(int timeoutMs)
{
    if (!m_isPrewarmed) prewarm();
    if (m_engineInitialized) return true;
    QElapsedTimer timer;
    timer.start();
    while (!m_engineInitialized && timer.elapsed() < timeoutMs) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(10);
    }
    return m_engineInitialized;
}

AudioEngine::~AudioEngine()
{
    if (m_workerThread.isRunning()) {
        emit requestShutdown();
        m_workerThread.quit();
        m_workerThread.wait(3000);
    }
}

void AudioEngine::setWindowActive(bool active)
{
    if (m_windowActive == active) return;
    m_windowActive = active;
    emit windowActiveChanged();
    emit requestSetWindowActive(m_windowActive);
}

void AudioEngine::play(const QString &filePath)
{
    if (!m_isPrewarmed) {
        prewarm();
    }
    if (filePath.isEmpty()) return;

    m_currentTrack = filePath;
    emit trackChanged(m_currentTrack);

    // Sync playlist and current index
    int idx = m_playlist.indexOf(filePath);
    if (idx >= 0) {
        bool changed = (m_currentIndex != idx);
        m_currentIndex = idx;
        if (changed) {
            emit currentIndexChanged(m_currentIndex);
        }
        updateSubQueueModels();
    } else {
        m_playlist.append(filePath);
        m_currentIndex = m_playlist.size() - 1;
        emit playlistChanged();
        emit currentIndexChanged(m_currentIndex);
        if (m_queueModel) {
            TrackItem it = LibraryManager::instance()->getTrackMetadata(filePath);
            m_queueModel->addTrack(it);
            emit queueChanged();
        }
        updateSubQueueModels();
    }

    TrackItem item = LibraryManager::instance()->getTrackMetadata(filePath);
    m_currentTitle = item.title.trimmed().isEmpty() ? QFileInfo(filePath).completeBaseName() : item.title;
    m_currentArtist = item.artist.trimmed().isEmpty() ? "Unknown Artist" : item.artist;
    m_currentAlbum = item.album.trimmed().isEmpty() ? "Unknown Album" : item.album;
    m_currentCoverUrl = item.coverUrl;
    m_hasCover = item.hasCover && !item.coverUrl.isEmpty();
    m_currentFormat = item.format.isEmpty() ? QFileInfo(filePath).suffix().toUpper() : item.format;
    QString fmtUpper = m_currentFormat.toUpper();
    if (fmtUpper == "FLAC" || fmtUpper == "ALAC" || fmtUpper == "WAV" || fmtUpper == "APE" || fmtUpper == "AIFF") {
        m_currentEncoding = "Lossless";
    } else if (fmtUpper == "MP3" || fmtUpper == "AAC" || fmtUpper == "OGG" || fmtUpper == "OPUS" || fmtUpper == "M4A") {
        m_currentEncoding = "Lossy";
    } else {
        m_currentEncoding = "Lossless";
    }
    emit currentMetadataChanged();

    if (m_lyricsModel) {
        m_lyricsModel->loadLyrics(filePath);
    }

    emit requestPlay(filePath);
}

void AudioEngine::pause()
{
    emit requestPause();
}

void AudioEngine::resume()
{
    if (m_durationMs > 0 && m_positionMs >= m_durationMs) {
        seek(0);
        if (!m_currentTrack.isEmpty()) {
            play(m_currentTrack);
            return;
        }
    } else if (m_playbackState == PlaybackState::Stopped && !m_currentTrack.isEmpty()) {
        play(m_currentTrack);
        return;
    }
    emit requestResume();
}

void AudioEngine::stop()
{
    if (m_lyricsModel) {
        m_lyricsModel->updatePosition(0);
    }
    // Technical metadata (sample rate, channels, bitrate, etc.) remains cached for current track
    emit requestStop();
}

void AudioEngine::seek(qint64 positionMs)
{
    if (m_lyricsModel) {
        m_lyricsModel->updatePosition(positionMs);
    }
    emit requestSeek(positionMs);
}

void AudioEngine::setVolume(float volume)
{
    if (m_volume != volume) {
        m_volume = volume;
        emit volumeChanged(m_volume);
        emit requestSetVolume(m_volume);
    }
}

void AudioEngine::setExclusiveMode(bool exclusive)
{
    if (m_isExclusive != exclusive) {
        m_isExclusive = exclusive;
        emit exclusiveModeChanged(m_isExclusive);
        emit requestSetExclusive(m_isExclusive);
    }
}

void AudioEngine::setPlayMode(AudioEngine::PlayMode mode)
{
    if (m_playMode != mode) {
        m_playMode = mode;
        emit playModeChanged(m_playMode);
    }
}

bool AudioEngine::hasMoreTracksInSequential() const
{
    if (m_playlist.isEmpty()) return false;
    return (m_currentIndex >= 0 && m_currentIndex + 1 < m_playlist.size());
}

void AudioEngine::handleTrackEnded()
{
    emit trackEnded();
    qDebug() << "[AudioEngine] Track finished playing, current playMode:" << static_cast<int>(m_playMode);
    switch (m_playMode) {
    case PlayMode::RepeatOne:
        seek(0);
        play(m_currentTrack);
        break;
    case PlayMode::Shuffle:
    case PlayMode::RepeatAll:
        playNext();
        break;
    case PlayMode::Sequential:
        if (hasMoreTracksInSequential()) {
            playNext();
        } else {
            // Reached the end of playlist in sequential mode
            m_positionMs = m_durationMs;
            emit positionChanged(m_positionMs);
            m_playbackState = PlaybackState::Stopped;
            emit playbackStateChanged(m_playbackState);
            emit requestStop();
        }
        break;
    }
}

void AudioEngine::playNext()
{
    if (m_playlist.isEmpty()) {
        if (!m_currentTrack.isEmpty()) {
            seek(0);
            play(m_currentTrack);
        }
        return;
    }

    if (m_playlist.size() == 1) {
        if (m_playMode == PlayMode::Sequential) {
            m_positionMs = m_durationMs;
            emit positionChanged(m_positionMs);
            m_playbackState = PlaybackState::Stopped;
            emit playbackStateChanged(m_playbackState);
            emit requestStop();
        } else {
            seek(0);
            play(m_currentTrack);
        }
        return;
    }

    int nextIndex = 0;
    if (m_playMode == PlayMode::Shuffle) {
        if (m_playlist.size() > 1) {
            do {
                nextIndex = QRandomGenerator::global()->bounded(m_playlist.size());
            } while (nextIndex == m_currentIndex);
        } else {
            nextIndex = 0;
        }
    } else if (m_playMode == PlayMode::RepeatOne) {
        nextIndex = (m_currentIndex >= 0 && m_currentIndex < m_playlist.size()) ? m_currentIndex : 0;
    } else if (m_playMode == PlayMode::Sequential) {
        if (m_currentIndex + 1 < m_playlist.size()) {
            nextIndex = m_currentIndex + 1;
        } else {
            m_positionMs = m_durationMs;
            emit positionChanged(m_positionMs);
            m_playbackState = PlaybackState::Stopped;
            emit playbackStateChanged(m_playbackState);
            emit requestStop();
            return;
        }
    } else {
        nextIndex = (m_currentIndex + 1) % m_playlist.size();
    }

    m_currentIndex = nextIndex;
    emit currentIndexChanged(m_currentIndex);
    updateSubQueueModels();
    play(m_playlist.at(m_currentIndex));
}

void AudioEngine::playPrevious()
{
    // If playing for more than 3 seconds, seek back to the beginning
    if (m_positionMs > 3000) {
        seek(0);
        return;
    }

    if (m_playlist.isEmpty()) {
        if (!m_currentTrack.isEmpty()) {
            seek(0);
        }
        return;
    }

    if (m_playlist.size() == 1) {
        seek(0);
        play(m_currentTrack);
        return;
    }

    int prevIndex = 0;
    if (m_playMode == PlayMode::Shuffle) {
        if (m_playlist.size() > 1) {
            do {
                prevIndex = QRandomGenerator::global()->bounded(m_playlist.size());
            } while (prevIndex == m_currentIndex);
        } else {
            prevIndex = 0;
        }
    } else {
        prevIndex = (m_currentIndex - 1 + m_playlist.size()) % m_playlist.size();
    }

    m_currentIndex = prevIndex;
    emit currentIndexChanged(m_currentIndex);
    updateSubQueueModels();
    play(m_playlist.at(m_currentIndex));
}

void AudioEngine::setPlaylist(const QStringList &tracks, int startIndex)
{
    m_playlist = tracks;
    m_currentIndex = (startIndex >= 0 && startIndex < tracks.size()) ? startIndex : (tracks.isEmpty() ? -1 : 0);

    QList<TrackItem> items;
    items.reserve(tracks.size());
    for (const QString &path : tracks) {
        items.append(LibraryManager::instance()->getTrackMetadata(path));
    }
    m_queueModel->setTracks(items);
    updateSubQueueModels();

    emit playlistChanged();
    emit currentIndexChanged(m_currentIndex);
    emit queueChanged();
}

void AudioEngine::addToPlaylist(const QString &filePath)
{
    if (filePath.isEmpty()) return;
    if (!m_playlist.contains(filePath)) {
        m_playlist.append(filePath);
        TrackItem meta = LibraryManager::instance()->getTrackMetadata(filePath);
        m_queueModel->addTrack(meta);
        updateSubQueueModels();
        emit playlistChanged();
        emit queueChanged();
    }
}

void AudioEngine::insertTracksNext(const QStringList &tracks)
{
    if (tracks.isEmpty()) return;
    if (m_playlist.isEmpty()) {
        setPlaylist(tracks, 0);
        return;
    }
    int insertPos = (m_currentIndex >= 0 && m_currentIndex < m_playlist.size())
                    ? (m_currentIndex + 1)
                    : m_playlist.size();
    for (int i = 0; i < tracks.size(); ++i) {
        m_playlist.insert(insertPos + i, tracks[i]);
    }

    QList<TrackItem> items;
    items.reserve(m_playlist.size());
    for (const QString &p : m_playlist) {
        items.append(LibraryManager::instance()->getTrackMetadata(p));
    }
    m_queueModel->setTracks(items);
    updateSubQueueModels();
    emit playlistChanged();
    emit queueChanged();
}

void AudioEngine::clearQueue(bool keepCurrent)
{
    if (keepCurrent && !m_currentTrack.isEmpty()) {
        QString current = m_currentTrack;
        m_playlist.clear();
        m_playlist.append(current);
        m_currentIndex = 0;

        TrackItem currentItem = LibraryManager::instance()->getTrackMetadata(current);
        m_queueModel->setTracks({ currentItem });
    } else {
        m_playlist.clear();
        m_queueModel->clear();
        m_currentIndex = -1;
        m_currentTrack.clear();
        stop();
    }

    updateSubQueueModels();
    emit playlistChanged();
    emit currentIndexChanged(m_currentIndex);
    emit queueChanged();
}

void AudioEngine::removeFromQueue(int index)
{
    if (index < 0 || index >= m_playlist.size()) return;

    bool isCurrent = (index == m_currentIndex);
    m_playlist.removeAt(index);
    m_queueModel->removeTrack(index);

    if (m_playlist.isEmpty()) {
        m_currentIndex = -1;
        updateSubQueueModels();
        emit currentIndexChanged(-1);
        emit playlistChanged();
        emit queueChanged();
        stop();
        return;
    }

    if (isCurrent) {
        if (m_currentIndex >= m_playlist.size()) {
            m_currentIndex = 0;
        }
        updateSubQueueModels();
        emit currentIndexChanged(m_currentIndex);
        emit playlistChanged();
        emit queueChanged();
        play(m_playlist.at(m_currentIndex));
    } else {
        if (m_currentIndex > index) {
            m_currentIndex--;
        }
        updateSubQueueModels();
        emit currentIndexChanged(m_currentIndex);
        emit playlistChanged();
        emit queueChanged();
    }
}

void AudioEngine::moveQueueItem(int from, int to)
{
    if (from < 0 || from >= m_playlist.size() || to < 0 || to >= m_playlist.size() || from == to) return;
    m_playlist.move(from, to);
    m_queueModel->moveTrack(from, to);

    if (m_currentIndex == from) {
        m_currentIndex = to;
    } else if (from < m_currentIndex && to >= m_currentIndex) {
        m_currentIndex--;
    } else if (from > m_currentIndex && to <= m_currentIndex) {
        m_currentIndex++;
    }

    updateSubQueueModels();
    emit playlistChanged();
    emit currentIndexChanged(m_currentIndex);
    emit queueChanged();
}

void AudioEngine::shuffleQueue()
{
    if (m_playlist.size() <= 1) return;

    QString currentPath;
    if (m_currentIndex >= 0 && m_currentIndex < m_playlist.size()) {
        currentPath = m_playlist.at(m_currentIndex);
    }

    QList<TrackItem> items = m_queueModel->tracks();
    for (int i = m_playlist.size() - 1; i > 0; --i) {
        int j = QRandomGenerator::global()->bounded(i + 1);
        m_playlist.swapItemsAt(i, j);
        items.swapItemsAt(i, j);
    }
    m_queueModel->setTracks(items);

    if (!currentPath.isEmpty()) {
        m_currentIndex = m_playlist.indexOf(currentPath);
    }
    updateSubQueueModels();
    emit playlistChanged();
    emit currentIndexChanged(m_currentIndex);
    emit queueChanged();
}

void AudioEngine::playQueueIndex(int index)
{
    if (index < 0 || index >= m_playlist.size()) return;
    m_currentIndex = index;
    emit currentIndexChanged(m_currentIndex);
    updateSubQueueModels();
    play(m_playlist.at(m_currentIndex));
}

void AudioEngine::updateSubQueueModels()
{
    if (!m_queueModel || !m_playedModel || !m_nextModel) return;
    const QList<TrackItem> &all = m_queueModel->tracks();
    int cur = m_currentIndex;

    QList<TrackItem> played;
    QList<TrackItem> nexts;

    if (cur > 0 && cur <= all.size()) {
        played = all.mid(0, cur);
    }
    if (cur >= 0 && cur + 1 < all.size()) {
        nexts = all.mid(cur + 1);
    } else if (cur < 0) {
        nexts = all;
    }

    m_playedModel->setTracks(played);
    m_nextModel->setTracks(nexts);
}

// ============================================================================
// Equalizer Facade Implementation
// ============================================================================

static const QMap<QString, QList<float>> S_EQ_PRESETS = {
    { QStringLiteral("Flat"),       {0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f} },
    { QStringLiteral("Rock"),       {4.5f, 3.0f, 1.5f, 0.0f, -1.0f, -0.5f, 1.0f, 2.5f, 3.5f, 4.0f} },
    { QStringLiteral("Pop"),        {-1.5f, -0.5f, 1.0f, 3.0f, 4.5f, 3.5f, 1.5f, 0.5f, -0.5f, -1.0f} },
    { QStringLiteral("Classical"),  {4.0f, 3.0f, 2.5f, 2.0f, -1.0f, -1.0f, 0.0f, 2.0f, 3.0f, 3.5f} },
    { QStringLiteral("Bass Boost"), {6.0f, 5.0f, 4.0f, 2.5f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f} },
    { QStringLiteral("Vocal"),      {-2.0f, -1.5f, -1.0f, 1.5f, 4.0f, 4.5f, 3.0f, 1.5f, 0.0f, -1.0f} },
    { QStringLiteral("Electronic"), {4.5f, 4.0f, 1.0f, 0.0f, -2.0f, 2.0f, 1.0f, 2.0f, 4.0f, 4.5f} },
    { QStringLiteral("Jazz"),       {3.5f, 2.5f, 1.0f, 1.5f, -1.5f, -1.5f, 0.0f, 1.5f, 2.5f, 3.0f} }
};

QStringList AudioEngine::eqPresetNames() const
{
    return { QStringLiteral("Flat"), QStringLiteral("Rock"), QStringLiteral("Pop"),
             QStringLiteral("Classical"), QStringLiteral("Bass Boost"), QStringLiteral("Vocal"),
             QStringLiteral("Electronic"), QStringLiteral("Jazz") };
}

void AudioEngine::setEqEnabled(bool enabled)
{
    if (m_eqEnabled == enabled) return;
    m_eqEnabled = enabled;
    emit eqEnabledChanged(m_eqEnabled);
    emit requestSetEqEnabled(m_eqEnabled);
    saveEqSettings();
}

void AudioEngine::setEqPreamp(float preampDb)
{
    float val = std::clamp(preampDb, -12.0f, 12.0f);
    if (std::abs(m_eqPreamp - val) < 0.01f) return;
    m_eqPreamp = val;
    emit eqPreampChanged(m_eqPreamp);
    emit requestSetEqPreamp(m_eqPreamp);
    saveEqSettings();
}

void AudioEngine::setEqBand(int index, float gainDb)
{
    if (index < 0 || index >= 10 || index >= m_eqBands.size()) return;
    float val = std::clamp(gainDb, -12.0f, 12.0f);
    if (std::abs(m_eqBands[index] - val) < 0.01f) return;

    m_eqBands[index] = val;
    emit eqBandsChanged();
    emit requestSetEqBand(index, val);

    // Check if current band gains still match active preset
    if (m_eqPreset != QStringLiteral("Custom")) {
        auto it = S_EQ_PRESETS.find(m_eqPreset);
        if (it != S_EQ_PRESETS.end()) {
            bool matches = true;
            for (int i = 0; i < 10; ++i) {
                if (std::abs(m_eqBands[i] - it.value()[i]) >= 0.05f) {
                    matches = false;
                    break;
                }
            }
            if (!matches) {
                m_eqPreset = QStringLiteral("Custom");
                emit eqPresetChanged(m_eqPreset);
            }
        }
    }
    saveEqSettings();
}

void AudioEngine::setEqBandFrequency(int index, float frequency)
{
    if (index < 0 || index >= 10 || index >= m_eqBandFreqs.size()) return;
    float val = std::clamp(frequency, 20.0f, 20000.0f);
    if (std::abs(m_eqBandFreqs[index] - val) < 0.5f) return;

    m_eqBandFreqs[index] = val;
    emit eqBandParamsChanged();
    emit requestSetEqBandFrequency(index, val);
    saveEqSettings();
}

void AudioEngine::setEqBandQ(int index, float q)
{
    if (index < 0 || index >= 10 || index >= m_eqBandQs.size()) return;
    float val = std::clamp(q, 0.1f, 10.0f);
    if (std::abs(m_eqBandQs[index] - val) < 0.01f) return;

    m_eqBandQs[index] = val;
    emit eqBandParamsChanged();
    emit requestSetEqBandQ(index, val);
    saveEqSettings();
}

void AudioEngine::setEqBandBypass(int index, bool bypass)
{
    if (index < 0 || index >= 10 || index >= m_eqBandBypass.size()) return;
    if (m_eqBandBypass[index] == bypass) return;

    m_eqBandBypass[index] = bypass;
    emit eqBandParamsChanged();
    emit requestSetEqBandBypass(index, bypass);
    saveEqSettings();
}

void AudioEngine::dumpEqParams()
{
    emit requestDumpEqParams();
}

void AudioEngine::applyEqPreset(const QString &presetName)
{
    auto it = S_EQ_PRESETS.find(presetName);
    if (it == S_EQ_PRESETS.end()) return;

    m_eqPreset = presetName;
    const auto &presetValues = it.value();
    for (int i = 0; i < 10 && i < presetValues.size(); ++i) {
        m_eqBands[i] = presetValues[i];
    }

    emit eqPresetChanged(m_eqPreset);
    emit eqBandsChanged();
    emit requestSetEqBands(m_eqBands);
    saveEqSettings();
}

void AudioEngine::resetEq()
{
    // Reset gains, parametric params and preamp to Flat defaults; DO NOT disable m_eqEnabled!
    m_eqPreamp = 0.0f;
    m_eqPreset = QStringLiteral("Flat");
    static const float DEFAULT_EQ_FREQS[10] = {
        31.25f, 62.5f, 125.0f, 250.0f, 500.0f, 1000.0f, 2000.0f, 4000.0f, 8000.0f, 16000.0f
    };
    for (int i = 0; i < 10; ++i) {
        m_eqBands[i] = 0.0f;
        m_eqBandFreqs[i] = DEFAULT_EQ_FREQS[i];
        m_eqBandQs[i] = 1.414f;
        m_eqBandBypass[i] = false;
    }

    emit eqPreampChanged(m_eqPreamp);
    emit eqPresetChanged(m_eqPreset);
    emit eqBandsChanged();
    emit eqBandParamsChanged();

    emit requestSetEqPreamp(0.0f);
    emit requestSetEqBands(m_eqBands);
    for (int i = 0; i < 10; ++i) {
        emit requestSetEqBandFrequency(i, m_eqBandFreqs[i]);
        emit requestSetEqBandQ(i, m_eqBandQs[i]);
        emit requestSetEqBandBypass(i, m_eqBandBypass[i]);
    }

    saveEqSettings();
}

void AudioEngine::loadEqSettings()
{
    QSettings settings(PathManager::instance()->configFile(), QSettings::IniFormat);
    // Load from the selected device's stored config when present; otherwise fall
    // back to the base [Equalizer] group (the default for new devices).
    QString group = QStringLiteral("Equalizer");
    if (!m_selectedDevice.isEmpty()) {
        QString deviceGroup = QStringLiteral("Equalizer/Devices/") + sanitizeDeviceKey(m_selectedDevice);
        settings.beginGroup(deviceGroup);
        bool hasDeviceConfig = settings.contains("enabled") || settings.contains("bands");
        settings.endGroup();
        if (hasDeviceConfig) {
            group = deviceGroup;
        }
    }
    settings.beginGroup(group);
    m_eqEnabled = settings.value("enabled", false).toBool();
    m_eqPreamp = settings.value("preamp", 0.0f).toFloat();
    m_eqPreset = settings.value("preset", QStringLiteral("Flat")).toString();

    // Persisted per-band parametric arrays (new format).
    QVariant freqListVar = settings.value("bandFreqs");
    QVariant qListVar = settings.value("bandQs");
    QVariant bypassListVar = settings.value("bandBypass");

    if (freqListVar.isValid()) {
        // New format: read all per-band arrays.
        QList<QVariant> freqList = freqListVar.toList();
        for (int i = 0; i < 10 && i < freqList.size(); ++i) {
            m_eqBandFreqs[i] = freqList[i].toFloat();
        }
        // Read gain bands (saved as "bands" list of floats).
        QVariant bandListVar = settings.value("bands");
        if (bandListVar.isValid()) {
            QList<QVariant> gainList = bandListVar.toList();
            for (int i = 0; i < 10 && i < gainList.size(); ++i) {
                m_eqBands[i] = gainList[i].toFloat();
            }
        }
        if (qListVar.isValid()) {
            QList<QVariant> qList = qListVar.toList();
            for (int i = 0; i < 10 && i < qList.size(); ++i) {
                m_eqBandQs[i] = qList[i].toFloat();
            }
        }
        if (bypassListVar.isValid()) {
            QList<QVariant> bypassList = bypassListVar.toList();
            for (int i = 0; i < 10 && i < bypassList.size(); ++i) {
                m_eqBandBypass[i] = bypassList[i].toBool();
            }
        }
    } else {
        // Migration from old format: bands was a list of gain floats only.
        // Keep the gains; use default Fc/Q and bypass off.
        QVariant bandListVar = settings.value("bands");
        if (bandListVar.isValid()) {
            QList<QVariant> list = bandListVar.toList();
            for (int i = 0; i < 10 && i < list.size(); ++i) {
                m_eqBands[i] = list[i].toFloat();
            }
        } else {
            auto it = S_EQ_PRESETS.find(m_eqPreset);
            if (it != S_EQ_PRESETS.end()) {
                for (int i = 0; i < 10; ++i) {
                    m_eqBands[i] = it.value()[i];
                }
            }
        }
        // Freqs, Qs, and bypass stay at their defaults (initialized in constructor).
    }
    settings.endGroup();

    // Test hook: dump the loaded per-band params when RHX_EQ_DUMP is set.
    if (!qEnvironmentVariable("RHX_EQ_DUMP").isEmpty()) {
        qDebug() << "[AudioEngine][EQ-DUMP] LOADED from config:"
                 << "enabled=" << m_eqEnabled
                 << "preamp=" << m_eqPreamp
                 << "preset=" << m_eqPreset;
        for (int i = 0; i < 10; ++i) {
            qDebug() << "[AudioEngine][EQ-DUMP] band" << i
                     << "freq=" << m_eqBandFreqs[i]
                     << "gain=" << m_eqBands[i]
                     << "q=" << m_eqBandQs[i]
                     << "bypass=" << (m_eqBandBypass[i] ? "true" : "false");
        }
    }

    emit requestSetEqEnabled(m_eqEnabled);
    emit requestSetEqPreamp(m_eqPreamp);
    emit requestSetEqBands(m_eqBands);
    // Push per-band parametric params to the worker.
    for (int i = 0; i < 10; ++i) {
        emit requestSetEqBandFrequency(i, m_eqBandFreqs[i]);
        emit requestSetEqBandQ(i, m_eqBandQs[i]);
        emit requestSetEqBandBypass(i, m_eqBandBypass[i]);
    }

    // When RHX_EQ_DUMP is set, request a worker-side dump. Queued connections
    // deliver in FIFO order, so this runs after all param-setting signals above,
    // proving the per-band params reach the DSP and produce biquad coefficients.
    if (!qEnvironmentVariable("RHX_EQ_DUMP").isEmpty()) {
        emit requestDumpEqParams();
    }
}

void AudioEngine::saveEqSettings()
{
    QSettings settings(PathManager::instance()->configFile(), QSettings::IniFormat);
    // Persist to the selected device's group; fall back to the base [Equalizer]
    // group when no device is selected (e.g. before first device detection).
    QString group = QStringLiteral("Equalizer");
    if (!m_selectedDevice.isEmpty()) {
        group = QStringLiteral("Equalizer/Devices/") + sanitizeDeviceKey(m_selectedDevice);
    }
    settings.beginGroup(group);
    settings.setValue("enabled", m_eqEnabled);
    settings.setValue("preamp", m_eqPreamp);
    settings.setValue("preset", m_eqPreset);

    QList<QVariant> gainList;
    QList<QVariant> freqList;
    QList<QVariant> qList;
    QList<QVariant> bypassList;
    gainList.reserve(10);
    freqList.reserve(10);
    qList.reserve(10);
    bypassList.reserve(10);
    for (int i = 0; i < 10; ++i) {
        gainList.append(m_eqBands[i]);
        freqList.append(m_eqBandFreqs[i]);
        qList.append(m_eqBandQs[i]);
        bypassList.append(m_eqBandBypass[i]);
    }
    settings.setValue("bands", gainList);
    settings.setValue("bandFreqs", freqList);
    settings.setValue("bandQs", qList);
    settings.setValue("bandBypass", bypassList);
    settings.endGroup();
    // Force flush so persistence is observable immediately (e.g. on app exit).
    settings.sync();
}

// ============================================================================
// Output Device Management (Per-Device EQ Config, Selection & Unplug Fallback)
// ============================================================================

QString AudioEngine::sanitizeDeviceKey(const QString &name)
{
    QString key = name.trimmed();
    QStringList parts;
    QString current;
    for (const QChar &ch : key) {
        if (ch.isLetterOrNumber()) {
            current.append(ch);
        } else {
            if (!current.isEmpty()) {
                parts.append(current);
                current.clear();
            }
        }
    }
    if (!current.isEmpty()) {
        parts.append(current);
    }
    QString result = parts.join(QStringLiteral("_"));
    if (result.isEmpty()) {
        result = QStringLiteral("device");
    }
    return result;
}

void AudioEngine::selectOutputDevice(const QString &deviceName)
{
    if (m_selectedDevice == deviceName) {
        return;
    }
    m_selectedDevice = deviceName;
    m_deviceFallbackActive = false;
    emit selectedDeviceChanged(m_selectedDevice);
    emit deviceFallbackActiveChanged(false);
    // Load and apply this device's stored EQ config (or base defaults for a new
    // device) to the live chain.
    loadEqSettings();
}

void AudioEngine::onDeviceListChanged(const QStringList &names, const QStringList &keys)
{
    m_outputDevices = names;
    m_deviceKeys = keys;
    emit outputDevicesChanged();

    // If no device is selected yet, anchor to the system default device.
    if (m_selectedDevice.isEmpty() && !m_defaultDeviceName.isEmpty()
        && m_outputDevices.contains(m_defaultDeviceName)) {
        m_selectedDevice = m_defaultDeviceName;
        emit selectedDeviceChanged(m_selectedDevice);
        loadEqSettings();
        return;
    }

    // Unplug fallback: the currently selected device is no longer present.
    if (!m_selectedDevice.isEmpty() && !m_outputDevices.contains(m_selectedDevice)) {
        performDeviceFallback();
    }
}

void AudioEngine::checkDeviceRemoval()
{
    // Re-enumerate via the worker; onDeviceListChanged performs the removal check.
    if (m_selectedDevice.isEmpty()) {
        return;
    }
    emit requestEnumerateDevices();
}

void AudioEngine::performDeviceFallback()
{
    // (a) Pause playback automatically.
    pause();

    // (b) Fall back to the system default device (BASS already outputs to the
    // system default via BASS_Init(-1), so no BASS reinit is required).
    QString fallbackDevice = m_defaultDeviceName;
    if (fallbackDevice.isEmpty() && !m_outputDevices.isEmpty()) {
        fallbackDevice = m_outputDevices.first();
    }

    // (c) Show the fallback state.
    m_deviceFallbackActive = true;
    emit deviceFallbackActiveChanged(true);

    if (!fallbackDevice.isEmpty() && fallbackDevice != m_selectedDevice) {
        m_selectedDevice = fallbackDevice;
        emit selectedDeviceChanged(m_selectedDevice);
        // Apply the default device's stored config.
        loadEqSettings();
    }
}

bool AudioEngine::nativeEventFilter(const QByteArray &eventType, void *message, qintptr *result)
{
    Q_UNUSED(result);
#if defined(_WIN32)
    if (eventType == "windows_message") {
        MSG *msg = static_cast<MSG*>(message);
        if (msg && msg->message == WM_DEVICECHANGE) {
            // A device was added or removed; re-check the selected device.
            checkDeviceRemoval();
        }
    }
#else
    Q_UNUSED(eventType);
    Q_UNUSED(message);
#endif
    return false;
}

// ============================================================================
// EQ APO Configuration Import / Export
// ============================================================================

QString AudioEngine::formatEqValue(float value, int decimals)
{
    return QString::number(value, 'f', decimals);
}

QString AudioEngine::generateEqApoConfig() const
{
    QString content;
    content += QStringLiteral("# 0rhxPlayer EQ Configuration (Equalizer APO format)\n");
    content += QStringLiteral("Device: all\n");
    content += QStringLiteral("\n");
    for (int i = 0; i < 10; ++i) {
        bool on = !m_eqBandBypass[i];
        content += QStringLiteral("Filter %1: %2 PK Fc %3 Hz Gain %4 dB Q %5\n")
            .arg(i + 1)
            .arg(on ? QStringLiteral("ON") : QStringLiteral("OFF"))
            .arg(formatEqValue(m_eqBandFreqs[i], 2))
            .arg(formatEqValue(m_eqBands[i], 1))
            .arg(formatEqValue(m_eqBandQs[i], 2));
    }
    content += QStringLiteral("\n");
    content += QStringLiteral("Preamp: %1 dB\n").arg(formatEqValue(m_eqPreamp, 1));
    return content;
}

bool AudioEngine::parseApoPreampLine(const QString &line, float &preamp, QString &error)
{
    QRegularExpression re(QStringLiteral(
        "^Preamp\\s*:\\s*(-?\\d+(?:\\.\\d+)?)\\s+dB$"));
    QRegularExpressionMatch m = re.match(line);
    if (!m.hasMatch()) {
        error = QStringLiteral("malformed Preamp line");
        return false;
    }
    preamp = m.captured(1).toFloat();
    if (preamp < -12.0f || preamp > 12.0f) {
        error = QStringLiteral("preamp %1 dB out of range (-12 to +12)").arg(preamp);
        return false;
    }
    return true;
}

bool AudioEngine::parseApoFilterLine(const QString &line, int &filterIndex1Based, bool &on,
                                     QString &filterType, float &freq, float &gain, float &q,
                                     QString &error)
{
    // Format: Filter <n>: ON/OFF PK|Modal|PEQ Fc <freq> Hz Gain <gain> dB Q <q>
    // The filter number <n> is optional per APO spec.
    QRegularExpression re(QStringLiteral(
        "^Filter\\s*(\\d+)?\\s*:\\s*(ON|OFF)\\s+(PK|Modal|PEQ)\\s+"
        "Fc\\s+(\\d+(?:\\.\\d+)?)\\s+Hz\\s+Gain\\s+(-?\\d+(?:\\.\\d+)?)\\s+dB\\s+"
        "Q\\s+(\\d+(?:\\.\\d+)?)$"));
    QRegularExpressionMatch m = re.match(line);
    if (!m.hasMatch()) {
        error = QStringLiteral("malformed Filter line");
        return false;
    }

    if (m.captured(1).isEmpty()) {
        filterIndex1Based = 0; // no explicit number; caller assigns sequentially
    } else {
        filterIndex1Based = m.captured(1).toInt();
    }

    on = (m.captured(2) == QStringLiteral("ON"));
    filterType = m.captured(3);
    freq = m.captured(4).toFloat();
    gain = m.captured(5).toFloat();
    q = m.captured(6).toFloat();

    if (freq < 20.0f || freq > 20000.0f) {
        error = QStringLiteral("frequency %1 Hz out of range (20-20000)").arg(freq);
        return false;
    }
    if (gain < -12.0f || gain > 12.0f) {
        error = QStringLiteral("gain %1 dB out of range (-12 to +12)").arg(gain);
        return false;
    }
    if (q < 0.1f || q > 10.0f) {
        error = QStringLiteral("Q %1 out of range (0.1-10)").arg(q);
        return false;
    }
    return true;
}

bool AudioEngine::parseEqApoConfig(const QString &content, bool &enabled, float &preamp,
                                   QList<float> &bandFreqs, QList<float> &bandQs,
                                   QList<float> &bandGains, QList<bool> &bandBypass,
                                   QString &error)
{
    bandFreqs.clear();
    bandQs.clear();
    bandGains.clear();
    bandBypass.clear();
    for (int i = 0; i < 10; ++i) {
        bandFreqs.append(0.0f);
        bandQs.append(0.0f);
        bandGains.append(0.0f);
        bandBypass.append(false);
    }
    preamp = 0.0f;
    enabled = false;
    bool hasPreamp = false;
    int filterCount = 0;
    int sequentialIndex = 0;

    QStringList lines = content.split(QLatin1Char('\n'));
    for (int i = 0; i < lines.size(); ++i) {
        QString line = lines[i].trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char('#'))) {
            continue;
        }
        // Device section header: accepted, pattern ignored (applies to current device).
        if (line.startsWith(QStringLiteral("Device:"))) {
            continue;
        }
        // Preamp line
        if (line.startsWith(QStringLiteral("Preamp:"))) {
            if (!parseApoPreampLine(line, preamp, error)) {
                error = QStringLiteral("Line %1: %2").arg(i + 1).arg(error);
                return false;
            }
            hasPreamp = true;
            continue;
        }
        // Filter line
        if (line.startsWith(QStringLiteral("Filter"))) {
            int filterIndex1Based = 0;
            bool on = false;
            QString filterType;
            float freq = 0.0f, gain = 0.0f, q = 0.0f;
            if (!parseApoFilterLine(line, filterIndex1Based, on, filterType, freq, gain, q, error)) {
                error = QStringLiteral("Line %1: %2").arg(i + 1).arg(error);
                return false;
            }
            int bandIndex;
            if (filterIndex1Based > 0) {
                bandIndex = filterIndex1Based - 1;
            } else {
                bandIndex = sequentialIndex;
                sequentialIndex++;
            }
            if (bandIndex < 0 || bandIndex >= 10) {
                error = QStringLiteral("Line %1: filter index out of range (1-10)").arg(i + 1);
                return false;
            }
            bandFreqs[bandIndex] = freq;
            bandQs[bandIndex] = q;
            bandGains[bandIndex] = gain;
            bandBypass[bandIndex] = !on;
            if (on) enabled = true;
            filterCount++;
            continue;
        }
        // Unknown command: reject with error (no silent garbage application)
        error = QStringLiteral("Line %1: unrecognized command '%2'").arg(i + 1).arg(line);
        return false;
    }

    if (filterCount == 0 && !hasPreamp) {
        error = QStringLiteral("No EQ configuration found in file");
        return false;
    }
    // A non-zero preamp also implies the EQ should be active.
    if (std::abs(preamp) > 0.01f) enabled = true;

    return true;
}

bool AudioEngine::exportEqToFile(const QString &filePath)
{
    QFile file(filePath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        m_eqLastImportError = QStringLiteral("Cannot write to file");
        emit eqLastImportErrorChanged();
        return false;
    }
    QTextStream out(&file);
    out << generateEqApoConfig();
    file.close();
    return true;
}

bool AudioEngine::importEqFromFile(const QString &filePath)
{
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        m_eqLastImportError = QStringLiteral("Cannot read file");
        emit eqLastImportErrorChanged();
        return false;
    }
    QTextStream in(&file);
    QString content = in.readAll();
    file.close();

    bool enabled = false;
    float preamp = 0.0f;
    QList<float> bandFreqs, bandQs, bandGains;
    QList<bool> bandBypass;
    QString error;

    if (!parseEqApoConfig(content, enabled, preamp, bandFreqs, bandQs, bandGains, bandBypass, error)) {
        m_eqLastImportError = error;
        emit eqLastImportErrorChanged();
        return false;
    }

    // Apply parsed parameters using the T4 setters (each clamps to valid ranges).
    setEqEnabled(enabled);
    setEqPreamp(preamp);
    for (int i = 0; i < 10; ++i) {
        setEqBandFrequency(i, bandFreqs[i]);
        setEqBandQ(i, bandQs[i]);
        setEqBand(i, bandGains[i]);
        setEqBandBypass(i, bandBypass[i]);
    }

    // Imported configuration is a custom preset.
    if (m_eqPreset != QStringLiteral("Custom")) {
        m_eqPreset = QStringLiteral("Custom");
        emit eqPresetChanged(m_eqPreset);
    }

    m_eqLastImportError.clear();
    emit eqLastImportErrorChanged();
    return true;
}


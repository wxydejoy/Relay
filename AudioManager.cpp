#include "AudioManager.h"

#ifdef Q_OS_WIN
#define INITGUID
#include <windows.h>
#include <mmdeviceapi.h>
#include <functiondiscoverykeys_devpkey.h>
#include <objbase.h>

// Undocumented Windows API — CLSID and IID must not be confused.
// CLSID: CPolicyConfigClient
// IID:   IPolicyConfig
MIDL_INTERFACE("F8679F50-850A-41CF-9C72-430F290290C8")
IPolicyConfig : public IUnknown
{
public:
    virtual HRESULT STDMETHODCALLTYPE GetMixFormat(PCWSTR, WAVEFORMATEX **) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDeviceFormat(PCWSTR, INT, WAVEFORMATEX **) = 0;
    virtual HRESULT STDMETHODCALLTYPE ResetDeviceFormat(PCWSTR) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDeviceFormat(PCWSTR, WAVEFORMATEX *, WAVEFORMATEX *) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetProcessingPeriod(PCWSTR, INT, PINT64, PINT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetProcessingPeriod(PCWSTR, PINT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetShareMode(PCWSTR, struct DeviceShareMode *) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetShareMode(PCWSTR, struct DeviceShareMode *) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPropertyValue(PCWSTR, const PROPERTYKEY &, PROPVARIANT *) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetPropertyValue(PCWSTR, const PROPERTYKEY &, PROPVARIANT *) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDefaultEndpoint(PCWSTR deviceId, ERole role) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetEndpointVisibility(PCWSTR, INT) = 0;
};

static const CLSID CLSID_PolicyConfigClient =
    {0x870af99c, 0x171d, 0x4f9e, {0xaf, 0x0d, 0xe6, 0x3d, 0xf4, 0x0c, 0x2b, 0xc9}};

static const IID IID_IPolicyConfig =
    {0xf8679f50, 0x850a, 0x41cf, {0x9c, 0x72, 0x43, 0x0f, 0x29, 0x02, 0x90, 0xc8}};
#endif

AudioManager::AudioManager(QObject *parent)
    : QObject(parent)
{
#ifdef Q_OS_WIN
    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    m_comInitialized = SUCCEEDED(hr) || hr == RPC_E_CHANGED_MODE;
#endif
}

AudioManager::~AudioManager()
{
#ifdef Q_OS_WIN
    if (m_comInitialized)
        CoUninitialize();
#endif
}

QVector<AudioDevice> AudioManager::listOutputDevices() const
{
    QVector<AudioDevice> devices;
#ifdef Q_OS_WIN
    if (!m_comInitialized)
        return devices;

    IMMDeviceEnumerator *enumerator = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                __uuidof(IMMDeviceEnumerator),
                                reinterpret_cast<void **>(&enumerator))))
        return devices;

    IMMDeviceCollection *collection = nullptr;
    if (FAILED(enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &collection))) {
        enumerator->Release();
        return devices;
    }

    UINT count = 0;
    collection->GetCount(&count);
    for (UINT i = 0; i < count; ++i) {
        IMMDevice *device = nullptr;
        if (FAILED(collection->Item(i, &device)))
            continue;

        LPWSTR id = nullptr;
        if (SUCCEEDED(device->GetId(&id)) && id) {
            AudioDevice entry;
            entry.id = QString::fromWCharArray(id);
            CoTaskMemFree(id);

            IPropertyStore *props = nullptr;
            if (SUCCEEDED(device->OpenPropertyStore(STGM_READ, &props))) {
                PROPVARIANT var;
                PropVariantInit(&var);
                if (SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &var)) && var.vt == VT_LPWSTR)
                    entry.name = QString::fromWCharArray(var.pwszVal);
                PropVariantClear(&var);
                props->Release();
            }

            if (entry.name.isEmpty())
                entry.name = entry.id;

            devices.append(entry);
        }
        device->Release();
    }

    collection->Release();
    enumerator->Release();
#endif
    return devices;
}

QString AudioManager::defaultDeviceId() const
{
#ifdef Q_OS_WIN
    if (!m_comInitialized)
        return {};

    IMMDeviceEnumerator *enumerator = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                __uuidof(IMMDeviceEnumerator),
                                reinterpret_cast<void **>(&enumerator))))
        return {};

    IMMDevice *device = nullptr;
    if (FAILED(enumerator->GetDefaultAudioEndpoint(eRender, eMultimedia, &device))) {
        enumerator->Release();
        return {};
    }

    LPWSTR id = nullptr;
    QString result;
    if (SUCCEEDED(device->GetId(&id)) && id) {
        result = QString::fromWCharArray(id);
        CoTaskMemFree(id);
    }

    device->Release();
    enumerator->Release();
    return result;
#else
    return {};
#endif
}

QString AudioManager::deviceName(const QString &deviceId) const
{
    for (const AudioDevice &d : listOutputDevices()) {
        if (d.id == deviceId)
            return d.name;
    }
    return {};
}

bool AudioManager::setDefaultDevice(const QString &deviceId)
{
#ifdef Q_OS_WIN
    if (!m_comInitialized || deviceId.isEmpty())
        return false;

    IPolicyConfig *policy = nullptr;
    if (FAILED(CoCreateInstance(CLSID_PolicyConfigClient, nullptr, CLSCTX_ALL,
                                IID_IPolicyConfig,
                                reinterpret_cast<void **>(&policy))))
        return false;

    const std::wstring wid = deviceId.toStdWString();
    const ERole roles[] = {eConsole, eMultimedia, eCommunications};
    bool ok = true;
    for (ERole role : roles) {
        if (FAILED(policy->SetDefaultEndpoint(wid.c_str(), role)))
            ok = false;
    }

    policy->Release();
    if (ok)
        emit devicesChanged();
    return ok;
#else
    Q_UNUSED(deviceId);
    return false;
#endif
}

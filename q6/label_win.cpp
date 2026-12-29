// Bluetooth LE for the label printer, through Windows' own interface
#include <winrt/Windows.Devices.Bluetooth.Advertisement.h>
#include <winrt/Windows.Devices.Bluetooth.GenericAttributeProfile.h>
#include <winrt/Windows.Devices.Bluetooth.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Storage.Streams.h>
#include <condition_variable>
#include <mutex>
#include "label.h"

namespace q6 {
namespace {
using namespace winrt::Windows::Devices::Bluetooth;
using namespace winrt::Windows::Devices::Bluetooth::Advertisement;
using namespace winrt::Windows::Devices::Bluetooth::GenericAttributeProfile;
using namespace winrt::Windows::Storage::Streams;

struct Shared { // the events may still arrive while the printer is being closed
    std::mutex lock;
    std::condition_variable news;
    Bytes input;
    uint64_t address = 0;
    BluetoothAddressType kind = BluetoothAddressType::Public;
};

class Radio : public LabelPrinter::Channel {
    std::shared_ptr<Shared> shared = std::make_shared<Shared>();
    const std::atomic<bool> &stop;
    BluetoothLEDevice device{nullptr};
    GattCharacteristic port{nullptr};
    winrt::event_token token{};

    void alive() const { require(!stop, "Cancelled."); }
    // Wait for something the events bring, but look after stop now and then
    template <class F> bool until(int ms, F ready) {
        QElapsedTimer t;
        t.start();
        std::unique_lock hold(shared->lock);
        while (!ready()) {
            alive();
            if (t.elapsed() >= ms)
                return false;
            shared->news.wait_for(hold, std::chrono::milliseconds(qMin<qint64>(200, ms - t.elapsed())));
        }
        return true;
    }
    void find() {
        BluetoothLEAdvertisementWatcher watcher;
        watcher.ScanningMode(BluetoothLEScanningMode::Active); // the name comes with the answer to a scan
        const auto seen = watcher.Received([s = shared](auto &&, const BluetoothLEAdvertisementReceivedEventArgs &e) {
            const auto name = e.Advertisement().LocalName();
            if (!QStringView(name.c_str(), qsizetype(name.size())).startsWith(u"D110", Qt::CaseInsensitive))
                return;
            std::lock_guard hold(s->lock);
            s->address = e.BluetoothAddress();
            s->kind = e.BluetoothAddressType();
            s->news.notify_all();
        });
        watcher.Start();
        const auto end = qScopeGuard([&] {
            watcher.Received(seen);
            if (watcher.Status() == BluetoothLEAdvertisementWatcherStatus::Started)
                watcher.Stop();
        });
        require(until(10000, [&] { return shared->address != 0 || watcher.Status() == BluetoothLEAdvertisementWatcherStatus::Aborted; }) && shared->address,
                "No Niimbot D110 found. Is it switched on, Bluetooth on, and the Niimbot app closed?");
    }
    bool open() {
        const auto services = device.GetGattServicesAsync(BluetoothCacheMode::Uncached).get();
        if (services.Status() != GattCommunicationStatus::Success)
            return false;
        for (const auto &service : services.Services()) {
            if (BluetoothUuidHelper::TryGetShortId(service.Uuid())) // a standard service
                continue;
            const auto found = service.GetCharacteristicsAsync(BluetoothCacheMode::Uncached).get();
            if (found.Status() != GattCommunicationStatus::Success)
                continue;
            constexpr auto needed = GattCharacteristicProperties::Notify | GattCharacteristicProperties::WriteWithoutResponse;
            for (const auto &c : found.Characteristics())
                if ((c.CharacteristicProperties() & needed) == needed) {
                    port = c;
                    return true;
                }
        }
        return false;
    }

  public:
    explicit Radio(const std::atomic<bool> &s, const std::function<void(QString)> &progress) : stop(s) {
        find();
        progress("Connecting…");
        device = BluetoothLEDevice::FromBluetoothAddressAsync(shared->address, shared->kind).get();
        require(device != nullptr, "Could not connect to the printer.");
        bool ok = false;
        for (int i = 0; i < 3 && !(ok = open()); i++) {
            alive();
            wait(500);
        }
        require(ok, "Could not connect to the printer.");
        token = port.ValueChanged([s = shared](auto &&, const GattValueChangedEventArgs &e) {
            const auto b = e.CharacteristicValue();
            std::lock_guard hold(s->lock);
            s->input.append(reinterpret_cast<const char *>(b.data()), b.Length());
            s->news.notify_all();
        });
        require(port.WriteClientCharacteristicConfigurationDescriptorAsync(GattClientCharacteristicConfigurationDescriptorValue::Notify).get() ==
                    GattCommunicationStatus::Success, "Could not connect to the printer.");
    }
    ~Radio() override {
        try {
            if (port) {
                port.ValueChanged(token);
                port.Service().Close();
            }
            if (device)
                device.Close();
        } catch (const winrt::hresult_error &) { // it is gone already
        }
    }
    void send(const Bytes &b) override {
        alive();
        Buffer out(uint32_t(b.size()));
        out.Length(uint32_t(b.size()));
        memcpy(out.data(), b.constData(), size_t(b.size()));
        require(port.WriteValueAsync(out, GattWriteOption::WriteWithoutResponse).get() == GattCommunicationStatus::Success,
                "The connection to the printer was lost.");
    }
    Bytes receive(int ms) override {
        until(ms, [&] { return !shared->input.isEmpty(); });
        std::lock_guard hold(shared->lock);
        return std::exchange(shared->input, {});
    }
    void wait(int ms) override { QThread::msleep(ulong(ms)); }
};
} // namespace

void printOverBluetooth(const QImage &label, const std::function<void(QString)> &progress, const std::atomic<bool> &stop) {
    winrt::init_apartment();
    const auto end = qScopeGuard([] { winrt::uninit_apartment(); });
    try {
        Radio radio(stop, progress);
        progress("Printing…");
        LabelPrinter(radio).print(label);
    } catch (const winrt::hresult_error &e) {
        const auto why = e.message();
        throw std::runtime_error(("Bluetooth: " + QStringView(why.c_str(), qsizetype(why.size())).toString().trimmed()).toStdString());
    }
}
} // namespace q6

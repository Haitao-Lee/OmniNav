#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <limits>
#include <optional>
#include <stdexcept>
#include <vector>

#include <QApplication>
#include <QBuffer>
#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMessageBox>
#include <QScrollBar>
#include <QTemporaryDir>
#include <QTimer>
#include <QTcpServer>
#include <QTcpSocket>

#include <vtkAutoInit.h>
#include <vtkFixedPointVolumeRayCastMapper.h>
#include <vtkImageReslice.h>
#include <vtkImageThreshold.h>
#include <vtkActorCollection.h>
#include <vtkImageMapper3D.h>
#include <vtkMapper.h>
#include <vtkMath.h>
#include <vtkOpenGLRenderWindow.h>
#include <vtkOutputWindow.h>
#include <vtkProperty.h>
#include <vtkMetaImageWriter.h>
#include <vtkNew.h>
#include <vtkSphereSource.h>
#include <vtkSTLWriter.h>
#include <vtkVolumeCollection.h>
#include <vtkWindowToImageFilter.h>

#include <itkGDCMImageIO.h>
#include <itkImage.h>
#include <itkImageFileWriter.h>
#include <itkMetaDataObject.h>

#include "OmniNav.h"
#include "UiSurfaceAudit.h"
#include "PurePerformanceAudit.h"
#include "DataActionsAudit.h"
#include "WorkspaceActionsAudit.h"
#include "PaintGestureAudit.h"
#include "ElectromagneticNavigationAudit.h"
#include "UiTheme.h"
#include "BufferedReader.h"
#include "SystemCRC.h"
#include "GeometryUtils.h"
#include "IOUtility.h"
#include "TcpConnection.h"

VTK_MODULE_INIT(vtkRenderingOpenGL2)
VTK_MODULE_INIT(vtkInteractionStyle)
VTK_MODULE_INIT(vtkRenderingFreeType)
VTK_MODULE_INIT(vtkRenderingVolumeOpenGL2)

namespace {
constexpr int kViews = 4;
constexpr int kScrollSteps = 48;
constexpr int kInputIntervalMs = 16;
constexpr std::array<int, 3> kSliceViews = {0, 2, 3};

// An unexpected importer/UI dialog must fail the offline audit, not wait for a user.
class ControlAuditDialogs final : public QObject {
public:
    ControlAuditDialogs() : oldSetting(QCoreApplication::testAttribute(Qt::AA_DontUseNativeDialogs)) {
        QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
        qApp->installEventFilter(this);
    }
    ~ControlAuditDialogs() override {
        qApp->removeEventFilter(this);
        QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs, oldSetting);
    }
    bool seen = false;
private:
    bool eventFilter(QObject* object, QEvent* event) override {
        if (event->type() == QEvent::Show) {
            if (auto* dialog = qobject_cast<QDialog*>(object)) {
                dialog->setAttribute(Qt::WA_DontShowOnScreen);
                seen = true;
                std::fprintf(stderr, "unexpected_ui_dialog=%s\n", qPrintable(dialog->windowTitle()));
                QTimer::singleShot(0, dialog, &QDialog::reject);
            }
        }
        return false;
    }
    bool oldSetting;
};

void drainEvents(int ms)
{
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}

bool makeFixtures(const QTemporaryDir& dir)
{
    if (!dir.isValid()) return false;

    vtkNew<vtkImageData> image;
    image->SetDimensions(256, 240, 144);
    image->SetOrigin(-102.4, -108.0, -108.0);
    image->SetSpacing(0.8, 0.9, 1.5);
    image->AllocateScalars(VTK_SHORT, 1);
    for (int z = 0; z < 144; ++z) {
        for (int y = 0; y < 240; ++y) {
            auto* row = static_cast<short*>(image->GetScalarPointer(0, y, z));
            for (int x = 0; x < 256; ++x) {
                const int r2 = (x - 127) * (x - 127) + (y - 118) * (y - 118) +
                    2 * (z - 72) * (z - 72);
                row[x] = r2 < 2600 ? static_cast<short>(500 + (x + y + z) % 250) :
                         r2 < 8000 ? static_cast<short>(40 + (x + z) % 50) : -1000;
            }
        }
    }
    vtkNew<vtkMetaImageWriter> imageWriter;
    imageWriter->SetFileName(dir.filePath("synthetic.mha").toLocal8Bit().constData());
    imageWriter->SetCompression(false);
    imageWriter->SetInputData(image);
    imageWriter->Write();

    vtkNew<vtkSphereSource> sphere;
    sphere->SetRadius(42.0);
    sphere->SetThetaResolution(240);
    sphere->SetPhiResolution(160);
    vtkNew<vtkSTLWriter> meshWriter;
    meshWriter->SetFileName(dir.filePath("synthetic.stl").toLocal8Bit().constData());
    meshWriter->SetFileTypeToBinary();
    meshWriter->SetInputConnection(sphere->GetOutputPort());
    return meshWriter->Write() && QFile::exists(dir.filePath("synthetic.mha"));
}

struct ViewStats {
    QElapsedTimer timer;
    std::vector<double> renderMs;

    static void observe(vtkObject*, unsigned long event, void* state, void*)
    {
        auto& self = *static_cast<ViewStats*>(state);
        if (event == vtkCommand::StartEvent) {
            self.timer.start();
        } else if (self.timer.isValid()) {
            self.renderMs.push_back(self.timer.nsecsElapsed() / 1e6);
            self.timer.invalidate();
        }
    }
};

struct CameraWarnings {
    int parallelViewUp = 0;

    explicit CameraWarnings(vtkOutputWindow* output) : output(output)
    {
        vtkNew<vtkCallbackCommand> observer;
        observer->SetClientData(this);
        observer->SetCallback(observe);
        tag = output->AddObserver(vtkCommand::WarningEvent, observer);
    }

    ~CameraWarnings() { output->RemoveObserver(tag); }

private:
    static void observe(vtkObject*, unsigned long, void* state, void* message)
    {
        if (message && QByteArray(static_cast<const char*>(message)).contains(
                "Resetting view-up since view plane normal is parallel")) {
            ++static_cast<CameraWarnings*>(state)->parallelViewUp;
        }
    }

    vtkOutputWindow* output;
    unsigned long tag;
};

bool camerasHaveValidViewUp(const OmniNav& window)
{
    for (const auto& renderer : window.getRenderers()) {
        auto* camera = renderer->GetActiveCamera();
        if (!(std::abs(vtkMath::Dot(camera->GetViewUp(), camera->GetViewPlaneNormal())) <= 0.999)) {
            return false;
        }
    }
    return true;
}

bool verifyTransport()
{
    using IOUtility::PacketReadResult;
    EasyBuffer storage(0);
    nonstd::span<char> payload;
    QByteArray wire(1, '\0');
    QBuffer device(&wire);
    if (!device.open(QIODevice::ReadOnly)) return false;
    const auto read = [&] { return IOUtility::ReadAvailablePacket(&device, storage, payload); };
    if (read() != PacketReadResult::Incomplete || device.pos() != 0) return false;
    wire.append(char(4));
    wire.append('U');
    if (read() != PacketReadResult::Incomplete || device.pos() != 0) return false;
    wire.append(char(1));
    wire.append(QByteArray("\0\x04S\x01", 4));
    if (read() != PacketReadResult::Ready || payload.size() != 2 || payload[0] != 'U') return false;
    if (read() != PacketReadResult::Ready || payload.size() != 2 || payload[0] != 'S') return false;
    if (read() != PacketReadResult::Incomplete) return false;
    wire.append(QByteArray("\0\x02", 2));
    if (read() != PacketReadResult::Error || !payload.empty()) return false;
    if (IOUtility::ReadPacket(&device, storage).size() != 0) return false;
    QBuffer output;
    if (!output.open(QIODevice::WriteOnly)) return false;
    const QByteArray tooLarge(65534, 'x');
    if (IOUtility::WritePacket(&output, {tooLarge.constData(), static_cast<size_t>(tooLarge.size())}) ||
        !output.data().isEmpty()) return false;

    QTcpServer server;
    if (!server.listen(QHostAddress::LocalHost, 0)) return false;
    TcpConnection client;
    const auto port = std::to_string(server.serverPort());
    if (!client.connect("127.0.0.1", port.c_str()) ||
        (!server.hasPendingConnections() && !server.waitForNewConnection(500))) return false;
    auto* peer = server.nextPendingConnection();
    const QByteArray bytes = QByteArray::fromHex("785634F2");
    if (!peer || peer->write(bytes) != bytes.size() ||
        (!peer->flush() && peer->bytesToWrite() != 0)) return false;
    BufferedReader reader(&client);
    if (!reader.readBytes(4) || reader.get_uint32() != 0xF2345678u) return false;
    SystemCRC crc;
    QByteArray frame(65535, '\0');
    for (int i = 0; i < frame.size(); ++i) frame[i] = static_cast<char>(i % 251);
    if (peer->write(frame) != frame.size() || (!peer->flush() && peer->bytesToWrite() != 0) ||
        !reader.readBytes(31) || !reader.readBytes(frame.size() - 31)) return false;
    const auto sum = static_cast<uint16_t>(crc.calculateCRC16(frame.constData(), frame.size()));
    if (!reader.matchesCRC16(crc, 4, 65535, sum) ||
        reader.matchesCRC16(crc, 4, 65535, sum ^ 1) ||
        reader.matchesCRC16(crc, 5, 65535, sum) ||
        !reader.matchesCRC16(crc, 65539, 0, 0)) return false;
    frame[65534] = static_cast<char>(frame.at(65534) ^ 1);
    if (reader.matchesCRC16(crc, 4, 65535,
        static_cast<uint16_t>(crc.calculateCRC16(frame.constData(), frame.size())))) return false;
    peer->disconnectFromHost();
    if (reader.readBytes(1)) return false;
    client.disconnect();
    client.disconnect();
    return !client.isConnected();
}

bool writeDicomSeries(const QTemporaryDir& folder, const QString& prefix,
                      const std::string& uid, short value, bool oblique = false)
{
    using Slice = itk::Image<short, 2>;
    try {
        for (int i = 0; i < 3; ++i) {
            auto slice = Slice::New();
            Slice::SizeType size;
            size.Fill(16);
            Slice::IndexType start;
            start.Fill(0);
            slice->SetRegions(Slice::RegionType(start, size));
            slice->Allocate();
            slice->FillBuffer(value);
            auto& metadata = slice->GetMetaDataDictionary();
            const auto field = [&](const char* key, const std::string& value) {
                itk::EncapsulateMetaData<std::string>(metadata, key, value);
            };
            field("0008|0060", "CT");
            field("0008|0016", "1.2.840.10008.5.1.4.1.1.2");
            field("0020|000d", "1.2.826.0.1.3680043.10.901.1");
            field("0020|000e", uid);
            field("0008|0018", uid + "." + std::to_string(i + 1));
            field("0020|0013", std::to_string(i + 1));
            field("0020|0037", oblique ? "1\\0\\0\\0\\0.8660254\\0.5" : "1\\0\\0\\0\\1\\0");
            field("0020|0032", oblique
                ? "0\\" + std::to_string(-i) + "\\" + std::to_string(i * 1.7320508)
                : "0\\0\\" + std::to_string(2 * i));
            auto io = itk::GDCMImageIO::New();
            io->KeepOriginalUIDOn();
            auto writer = itk::ImageFileWriter<Slice>::New();
            writer->SetImageIO(io);
            writer->SetInput(slice);
            writer->SetFileName(folder.filePath(prefix + QString::number(i) + ".dcm").toLocal8Bit().constData());
            writer->Update();
        }
    } catch (const itk::ExceptionObject&) {
        return false;
    }
    return true;
}

bool verifyGeometry()
{
    Eigen::MatrixXd source(4, 3);
    source << 0, 0, 0, 10, 0, 0, 0, 11, 0, 0, 0, 12;
    const Eigen::Matrix3d rotation = Eigen::AngleAxisd(0.4, Eigen::Vector3d::UnitZ()).toRotationMatrix();
    const Eigen::RowVector3d translation(4, -6, 8);
    const Eigen::MatrixXd target = (source * rotation.transpose()).rowwise() + translation;
    const auto transform = GeometryUtils::computeRegistration(source, target);
    const Eigen::MatrixXd fitted = (source * transform.topLeftCorner<3, 3>().transpose()).rowwise() +
        transform.topRightCorner<3, 1>().transpose();
    if (!(fitted - target).isMuchSmallerThan(target, 1e-6)) return false;

    const auto rejects = [&](const Eigen::MatrixXd& a, const Eigen::MatrixXd& b) {
        try {
            GeometryUtils::computeRegistration(a, b);
        } catch (const std::invalid_argument&) {
            return true;
        }
        return false;
    };
    Eigen::MatrixXd line = Eigen::MatrixXd::Zero(4, 3);
    line.col(0) << 0, 1, 2, 3;
    Eigen::MatrixXd nonFinite = source;
    nonFinite(0, 0) = std::numeric_limits<double>::quiet_NaN();
    if (!rejects(source, target.topRows(3)) || !rejects(source.topRows(2), target.topRows(2)) ||
        !rejects(line, target) || !rejects(source, line) || !rejects(nonFinite, target)) return false;
    std::puts("registration_geometry_checks=1");

    QTemporaryDir scans;
    QTemporaryDir tilted;
    if (!scans.isValid() || !tilted.isValid() ||
        !writeDicomSeries(scans, "first", "1.2.826.0.1.3680043.10.901.2", 120)) return false;
    Image single(scans.path().toStdString(), "IJK");
    if (!single.getImageData() || single.getResolution()[2] != 3 ||
        single.getImageData()->GetScalarComponentAsDouble(0, 0, 0, 0) != 120) return false;
    if (!writeDicomSeries(scans, "second", "1.2.826.0.1.3680043.10.901.3", 320) ||
        !writeDicomSeries(tilted, "tilted", "1.2.826.0.1.3680043.10.901.4", 90, true)) return false;
    const Image ambiguous(scans.path().toStdString(), "IJK");
    const Image selected(scans.filePath("second1.dcm").toStdString(), "IJK");
    const Image oblique(tilted.path().toStdString(), "IJK");
    const bool pass = !ambiguous.getImageData() && ambiguous.getLoadError().find("multiple") != std::string::npos &&
        selected.getImageData() && selected.getResolution()[2] == 3 &&
        selected.getImageData()->GetScalarComponentAsDouble(0, 0, 0, 0) == 320 &&
        !oblique.getImageData() && oblique.getLoadError().find("non-axis-aligned") != std::string::npos;
    if (!pass) {
        std::printf("DICOM errors: ambiguous=%s selected=%s tilted=%s\n", ambiguous.getLoadError().c_str(),
                    selected.getLoadError().c_str(), oblique.getLoadError().c_str());
    }
    return pass;
}

using Stats = std::array<ViewStats, kViews>;
using Counts = std::array<size_t, kViews>;

void reset(Stats& stats)
{
    for (auto& view : stats) view.renderMs.clear();
}

Counts report(const char* name, Stats& stats, qint64 elapsedMs)
{
    Counts counts{};
    std::printf("%s elapsed_ms=%lld", name, static_cast<long long>(elapsedMs));
    for (int i = 0; i < kViews; ++i) {
        auto& samples = stats[i].renderMs;
        std::sort(samples.begin(), samples.end());
        counts[i] = samples.size();
        const size_t p95 = samples.empty() ? 0 : (samples.size() * 95 + 99) / 100 - 1;
        std::printf(" view%d=%zu/%.2fms_p95", i, counts[i],
                    samples.empty() ? 0.0 : samples[p95]);
    }
    std::puts("");
    return counts;
}

template <typename Step>
Counts replay(const char* name, Stats& stats, int steps, Step step)
{
    QElapsedTimer clock;
    QEventLoop loop;
    QTimer input;
    int ticks = 0;
    reset(stats);
    input.setTimerType(Qt::PreciseTimer);
    QObject::connect(&input, &QTimer::timeout, &loop, [&] {
        step(++ticks);
        if (ticks == steps) {
            input.stop();
            loop.quit();
        }
    });
    clock.start();
    input.start(kInputIntervalMs);
    loop.exec();
    const qint64 elapsedMs = clock.elapsed();
    drainEvents(250);
    return report(name, stats, elapsedMs);
}

Counts scroll(const char* name, QScrollBar& bar, Stats& stats)
{
    const int start = bar.maximum() / 2 - kScrollSteps / 2;
    bar.setValue(start);
    drainEvents(200);
    return replay(name, stats, kScrollSteps, [&](int step) { bar.setValue(start + step); });
}

QByteArray sliceHash(vtkAlgorithm* algorithm)
{
    algorithm->Update();
    auto* output = vtkImageData::SafeDownCast(algorithm->GetOutputDataObject(0));
    if (!output || !output->GetScalarPointer()) return {};
    const auto bytes = static_cast<int>(output->GetNumberOfPoints()) *
        output->GetScalarSize() * output->GetNumberOfScalarComponents();
    const auto* pixels = static_cast<const char*>(output->GetScalarPointer());
    return QCryptographicHash::hash(
        QByteArray::fromRawData(pixels, bytes), QCryptographicHash::Sha256).toHex();
}

void printSliceHashes(const Image& image)
{
    for (const auto& reslice : image.getReslices()) {
        std::printf("slice_sha256=%s\n", sliceHash(reslice).constData());
    }
}

bool contourMatches(const OmniNav& window, const Model3D& mesh)
{
    int matched = 0;
    for (int view : kSliceViews) {
        auto* actors = window.getContourRenderers()[view]->GetActors();
        actors->InitTraversal();
        while (auto* actor = actors->GetNextActor()) {
            auto* algorithm = actor->GetMapper() ? actor->GetMapper()->GetInputAlgorithm() : nullptr;
            if (!algorithm || !algorithm->IsA("vtkCutter")) continue;
            if (actor->GetVisibility() != mesh.getActor()->GetVisibility() ||
                actor->GetProperty()->GetOpacity() != mesh.getOpacity()) return false;
            const double* expected = mesh.getColor();
            const double* actual = actor->GetProperty()->GetColor();
            if (!std::equal(expected, expected + 3, actual)) return false;
            ++matched;
        }
    }
    return matched == 3;
}

vtkImageReslice* overlayReslice(vtkImageActor* actor)
{
    if (!actor || !actor->GetMapper()) return nullptr;
    for (auto* stage = actor->GetMapper()->GetInputAlgorithm(); stage;
         stage = stage->GetInputAlgorithm()) {
        if (auto* reslice = vtkImageReslice::SafeDownCast(stage)) return reslice;
    }
    return nullptr;
}

bool overlayMatches(vtkImageActor* actor, vtkImageReslice* slice)
{
    auto* overlay = overlayReslice(actor);
    return overlay && overlay->GetResliceAxes() == slice->GetResliceAxes();
}

bool thresholdMatchesFullMask(DataManager& manager, const Image& image)
{
    vtkNew<vtkImageThreshold> mask;
    mask->SetInputData(image.getImageData());
    mask->ThresholdBetween(manager.getUi().lower3Dbox->value(),
                           manager.getUi().upper3Dbox->value());
    mask->SetInValue(1);
    mask->SetOutValue(0);
    mask->SetOutputScalarTypeToUnsignedChar();
    mask->Update();

    for (int i = 0; i < 3; ++i) {
        auto* actor = manager.getThresholdOverlayActor(i);
        auto* colors = actor && actor->GetMapper() ? actor->GetMapper()->GetInputAlgorithm() : nullptr;
        auto* actual = colors ? colors->GetInputAlgorithm() : nullptr;
        if (!actual) return false;
        vtkNew<vtkImageReslice> reference;
        reference->SetInputData(mask->GetOutput());
        reference->SetResliceAxes(image.getReslices()[i]->GetResliceAxes());
        reference->SetOutputDimensionality(2);
        reference->SetInterpolationModeToNearestNeighbor();
        const auto pixels = sliceHash(actual);
        if (pixels.isEmpty() || pixels != sliceHash(reference)) return false;
    }
    return true;
}

int probeVolume(OmniNav& window, const Image& image)
{
    auto* gl = vtkOpenGLRenderWindow::SafeDownCast(window.getVtkRenderWindows()[1]);
    auto* renderer = window.getRenderers()[1].GetPointer();
    auto* volumes = renderer->GetVolumes();
    volumes->InitTraversal();
    auto* volume = volumes->GetNextVolume();
    if (!gl || !volume) return 16;

    vtkSmartPointer<vtkAbstractVolumeMapper> cpuMapper = volume->GetMapper();
    auto* cpu = vtkFixedPointVolumeRayCastMapper::SafeDownCast(cpuMapper);
    if (!cpu) return 16;
    vtkNew<vtkGPUVolumeRayCastMapper> gpu;
    gpu->SetInputData(image.getImageData());
    gpu->SetAutoAdjustSampleDistances(false);
    gpu->SetImageSampleDistance(cpu->GetImageSampleDistance());
    gpu->SetSampleDistance(cpu->GetSampleDistance());
    gpu->SetUseJittering(false);

    gl->MakeCurrent();
    for (const auto& line : QString::fromLatin1(gl->ReportCapabilities()).split('\n')) {
        if (line.contains("renderer string", Qt::CaseInsensitive)) {
            std::printf("%s\n", line.trimmed().toLatin1().constData());
        }
    }
    if (!gpu->IsRenderSupported(gl, volume->GetProperty())) {
        std::puts("gpu_volume_supported=0");
        return 0;
    }
    std::puts("gpu_volume_supported=1");

    vtkNew<vtkCamera> start;
    auto* camera = renderer->GetActiveCamera();
    start->DeepCopy(camera);
    const auto measure = [&](vtkAbstractVolumeMapper* mapper) {
        volume->SetMapper(mapper);
        volume->VisibilityOn();
        camera->DeepCopy(start);
        gl->Render();  // Exclude the first upload from steady-state measurements.
        QElapsedTimer timer;
        timer.start();
        for (int i = 0; i < 12; ++i) {
            camera->Azimuth(3.0);
            gl->Render();
            gl->MakeCurrent();
            gl->WaitForCompletion();
        }
        return timer.elapsed();
    };
    const auto capture = [&]() {
        gl->Render();
        vtkNew<vtkWindowToImageFilter> pixels;
        pixels->SetInput(gl);
        pixels->ShouldRerenderOff();
        pixels->ReadFrontBufferOff();
        return sliceHash(pixels);
    };

    const auto cpuMs = measure(cpuMapper);
    const auto cpuImage = capture();
    volume->VisibilityOff();
    const auto meshOnlyImage = capture();
    const auto gpuMs = measure(gpu);
    const auto gpuImage = capture();
    volume->SetMapper(cpuMapper);
    const bool capturesValid = !cpuImage.isEmpty() && !gpuImage.isEmpty() &&
        !meshOnlyImage.isEmpty() && cpuImage != meshOnlyImage && gpuImage != meshOnlyImage;
    std::printf("volume_probe cpu_ms=%lld gpu_ms=%lld captures_valid=%d identical_pixels=%d\n",
                static_cast<long long>(cpuMs), static_cast<long long>(gpuMs),
                capturesValid, capturesValid && cpuImage == gpuImage);
    return 0;
}
}  // namespace

int main(int argc, char** argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    vtkNew<vtkOutputWindow> diagnostics;
    vtkOutputWindow::SetInstance(diagnostics);
    CameraWarnings cameraWarnings(diagnostics);
    QCoreApplication::setAttribute(Qt::AA_EnableHighDpiScaling);
    QCoreApplication::setAttribute(Qt::AA_UseHighDpiPixmaps);
    auto format = QVTKOpenGLNativeWidget::defaultFormat();
    format.setProfile(QSurfaceFormat::CoreProfile);
    format.setVersion(3, 2);
    format.setDepthBufferSize(24);
    format.setStencilBufferSize(8);
    format.setSamples(0);
    QSurfaceFormat::setDefaultFormat(format);
    QApplication app(argc, argv);
    UiTheme::install(app);
    if (app.arguments().contains("--verify-em")) return verifyElectromagneticNavigation() ? 0 : 28;
    if (app.arguments().contains("--verify-data-actions")) return verifyDataActions() ? 0 : 24;
    if (app.arguments().contains("--verify-geometry")) {
        const bool passed = verifyGeometry();
        std::printf("geometry_input_checks=%d\n", passed);
        if (!passed) return 21;
        if (app.arguments().size() == 2) return 0;
    }
    if (app.arguments().contains("--verify-transport")) {
        const bool passed = verifyTransport();
        std::printf("transport_checks=%d\n", passed);
        if (!passed) return 18;
        if (app.arguments().size() == 2) return 0;
    }

    // Refuse optical/robot modules even if the test config was replaced.
    const bool emScene = app.arguments().contains("--verify-em-scene");
    QJsonArray modules{QStringLiteral("DataManager")};
    if (emScene) modules.append(QStringLiteral("ElectromagneticNavigation"));
    QFile config(app.applicationDirPath() + "/OmniNav_config.json");
    if (!config.open(QIODevice::ReadOnly) ||
        QJsonDocument::fromJson(config.readAll()).object()["modules"].toArray() != modules) {
        std::fprintf(stderr, "Benchmark requires its isolated test config.\n");
        return 1;
    }

    const auto args = app.arguments();
    std::optional<ControlAuditDialogs> auditDialogs;
    if (args.contains("--verify-controls")) auditDialogs.emplace();
    Stats stats;
    QTemporaryDir dir;
    if (!makeFixtures(dir)) return 2;
    OmniNav window;
    window.resize(1280, 840);
    window.setAttribute(Qt::WA_ShowWithoutActivating);
    if (qEnvironmentVariableIsSet("OMNINAV_QA_HIDDEN")) window.setAttribute(Qt::WA_DontShowOnScreen);
    window.show();
    drainEvents(400);
    if (emScene) return verifyElectromagneticScene(window) ? 0 : 29;
    if (args.contains("--verify-workspace")) return verifyWorkspaceActions(window, dir) ? 0 : 25;
    if (args.contains("--bench-workspace")) return benchmarkWorkspaceIO(window, dir) ? 0 : 27;
    if (args.contains("--verify-paint-input")) return verifyPaintGestures(window) ? 0 : 26;
    auto manager = window.getModule<DataManager>();
    if (!manager || !manager->addImage(dir.filePath("synthetic.mha").toStdString())) {
        return 3;
    }
    if (!QMetaObject::invokeMethod(manager.get(), "onImageTableDoubleClicked",
                                  Q_ARG(QTableWidgetItem*, manager->getUi().image_tw->item(0, 0)))) {
        return 4;
    }
    if (args.contains("--verify-pure")) {
        return verifyPurePerformance(*manager, dir, *window.getVtkRenderWindows()[1]) ? 0 : 23;
    }
    if (!manager->add3Dmodel(dir.filePath("synthetic.stl").toStdString(), "IJK")) return 5;
    if (!QMetaObject::invokeMethod(&window, "onChangeVolumeVisualState", Q_ARG(bool, false))) {
        return 6;
    }
    drainEvents(400);
    if (auditDialogs) {
        // All three CT slices and the STL are now displayed; the volume cannot occlude the STL.
        const bool passed = verifyUiSurfaces(window, *manager) && !auditDialogs->seen;
        std::printf("ui_controls_checks=%d\n", passed);
        if (!passed) return 22;
        auditDialogs.reset();
        // A controls-only invocation must not enter the later interactive paint-discard test.
        if (!args.contains("--verify") && !args.contains("--verify-next") &&
            !args.contains("--verify-camera") && !args.contains("--verify-ownership") &&
            !args.contains("--probe-volume")) return 0;
    }
    if (app.arguments().contains("--probe-volume")) {
        QMetaObject::invokeMethod(&window, "onChangeVolumeVisualState", Q_ARG(bool, true));
        drainEvents(250);
        return probeVolume(window, *manager->getImages().front());
    }

    const std::array<QWidget*, kViews> boxes = {window.getUi().view_box0,
        window.getUi().view_box1, window.getUi().view_box2, window.getUi().view_box3};
    std::array<QScrollBar*, kViews> bars{};
    for (int i = 0; i < kViews; ++i) {
        auto* widget = boxes[i]->findChild<QVTKOpenGLNativeWidget*>();
        bars[i] = boxes[i]->findChild<QScrollBar*>();
        if (!widget || !widget->isValid() || !bars[i]) return 7;
        vtkNew<vtkCallbackCommand> observer;
        observer->SetCallback(ViewStats::observe);
        observer->SetClientData(&stats[i]);
        auto renderWindow = window.getVtkRenderWindows()[i];
        renderWindow->AddObserver(vtkCommand::StartEvent, observer);
        renderWindow->AddObserver(vtkCommand::EndEvent, observer);
    }

    // Two narrow requests in the same event turn must both reach the screen.
    while (window.getCrossLineSign() != 0) {
        QMetaObject::invokeMethod(&window, "onCrossLinesUpdate");
    }
    const int firstAxial = bars[0]->value();
    bars[0]->setValue(firstAxial + 1);
    bars[0]->setValue(firstAxial);
    drainEvents(250);
    reset(stats);
    bars[0]->setValue(bars[0]->value() + 2);
    bars[2]->setValue(bars[2]->value() + 2);
    drainEvents(200);
    const Counts burst = report("two_slice_requests", stats, 0);

    auto image = manager->getImages().front();
    const auto before = image->getReslices()[2]->GetMTime();
    bars[0]->setValue(bars[0]->value() + 1);
    const bool untouchedSliceStable = before == image->getReslices()[2]->GetMTime();
    std::printf("unchanged_reslice_stable=%d\n", untouchedSliceStable);

    scroll("single_axial", *bars[0], stats);
    manager->signalProjectToggled(true);
    drainEvents(250);
    const Counts projected = scroll("axial_with_contour", *bars[0], stats);
    printSliceHashes(*image);
    auto* mesh = manager->getMeshes().front();
    mesh->setOpacity(0.6);
    mesh->getActor()->VisibilityOff();
    manager->signalUpdateViews();
    drainEvents(250);
    const bool contourAppearanceMatches = contourMatches(window, *mesh);
    mesh->getActor()->VisibilityOn();
    manager->signalUpdateViews();
    manager->signalProjectToggled(false);
    drainEvents(250);

    manager->signalSlicePlanesToggled(true);
    drainEvents(250);
    reset(stats);
    bars[0]->setValue(bars[0]->value() + 1);
    drainEvents(250);
    const Counts planes = report("slice_planes_with_crosshair_off", stats, 0);
    manager->signalSlicePlanesToggled(false);
    drainEvents(250);

    // Measure existing CPU volume drawing separately from CT slice updates.
    QMetaObject::invokeMethod(&window, "onChangeVolumeVisualState", Q_ARG(bool, true));
    drainEvents(400);
    reset(stats);
    QElapsedTimer volumeClock;
    volumeClock.start();
    auto renderer = window.getRenderers()[1];
    for (int i = 0; i < 12; ++i) {
        renderer->GetActiveCamera()->Azimuth(3.0);
        window.getVtkRenderWindows()[1]->Render();
    }
    report("volume_camera", stats, volumeClock.elapsed());

    // Exercise the display receiver only; the NDI and robot modules are absent.
    QMetaObject::invokeMethod(&window, "onChangeVolumeVisualState", Q_ARG(bool, false));
    drainEvents(250);
    const QVector<TrackedTool> syntheticTools{};
    reset(stats);
    if (!QMetaObject::invokeMethod(&window, "onUpdateNavigationInfo2DataManager",
                                   Q_ARG(QVector<TrackedTool>, syntheticTools))) return 9;
    drainEvents(250);
    const Counts tracking = report("tracking_display_signal", stats, 0);

    if (!QMetaObject::invokeMethod(manager.get(), "onThresholdToggled", Q_ARG(bool, true)) ||
        !QMetaObject::invokeMethod(manager.get(), "onPaintToggled", Q_ARG(bool, true))) return 10;
    bars[0]->setValue(bars[0]->value() + 1);
    bars[2]->setValue(bars[2]->value() + 1);
    bars[3]->setValue(bars[3]->value() + 1);
    drainEvents(250);
    bool overlaysMatch = true;
    for (int i = 0; i < 3; ++i) {
        overlaysMatch &= overlayMatches(manager->getThresholdOverlayActor(i), image->getReslices()[i])
            && overlayMatches(manager->getPaintOverlayActor(i), image->getReslices()[i]);
    }
    std::printf("contour_appearance_matches=%d overlay_axes_match=%d\n",
                contourAppearanceMatches, overlaysMatch);

    auto& ui = manager->getUi();
    QMetaObject::invokeMethod(&window, "onChangeVolumeVisualState", Q_ARG(bool, true));
    drainEvents(250);
    auto* volumes = window.getRenderers()[1]->GetVolumes();
    volumes->InitTraversal();
    auto* volume = volumes->GetNextVolume();
    if (!volume) return 11;
    auto* transfer = volume->GetProperty()->GetRGBTransferFunction();
    const auto transferBefore = transfer->GetMTime();
    const int windowStart = ui.lower2Dbox->value();
    const Counts windowLevel = replay("ct_window_level", stats, 24, [&](int step) {
        ui.lower2Dbox->setValue(windowStart + step);
    });
    const bool volumeTransferStable = transferBefore == transfer->GetMTime();

    ui.upper3Dbox->setValue(1000);
    ui.lower3Dbox->setValue(500);
    drainEvents(250);
    const Counts threshold = replay("threshold_preview", stats, 24, [&](int step) {
        ui.lower3Dbox->setValue(500 + step);
    });
    bars[0]->setValue(bars[0]->value() - 10);
    bars[2]->setValue(bars[2]->value() - 7);
    bars[3]->setValue(bars[3]->value() + 9);
    drainEvents(250);
    const bool nonzeroRangeCorrect = thresholdMatchesFullMask(*manager, *image);
    ui.lower3Dbox->setValue(-1);
    drainEvents(200);
    const bool thresholdCorrect = nonzeroRangeCorrect && thresholdMatchesFullMask(*manager, *image);

    // A repeated stroke at the same coordinates must not redraw any viewport.
    double brush[3] = {window.getLineCenter()[0], window.getLineCenter()[1],
                       window.getLineCenter()[2]};
    manager->paintAtPosition(0, brush);
    drainEvents(250);
    auto* paintSlice = overlayReslice(manager->getPaintOverlayActor(0));
    if (!paintSlice) return 12;
    const auto paintHash = sliceHash(paintSlice);
    const Counts repeatPaint = replay("repeated_paint", stats, 24, [&](int) {
        manager->paintAtPosition(0, brush);
    });
    const bool paintStable = paintHash == sliceHash(paintSlice);
    std::printf("volume_transfer_stable=%d threshold_matches_full_mask=%d paint_stable=%d\n",
                volumeTransferStable, thresholdCorrect, paintStable);
    std::printf("paint_sha256=%s\n", paintHash.constData());

    if (!QMetaObject::invokeMethod(&window, "onZoomView0")) return 14;
    drainEvents(250);
    reset(stats);
    manager->signalUpdateViews();
    drainEvents(250);
    const Counts singlePane = report("single_pane_update", stats, 0);
    reset(stats);
    if (!QMetaObject::invokeMethod(&window, "onZoomView0")) return 14;
    drainEvents(300);
    const Counts restored = report("restore_four_panes", stats, 0);

    const auto secondPath = dir.filePath("synthetic_second.mha");
    if (!QFile::copy(dir.filePath("synthetic.mha"), secondPath) ||
        !manager->addImage(secondPath.toStdString())) return 15;
    if (!QMetaObject::invokeMethod(manager.get(), "onImageTableDoubleClicked",
                                  Q_ARG(QTableWidgetItem*, ui.image_tw->item(1, 0))) ||
        manager->getCurrentVisualImageIndex() != 0) return 15;
    // Leave paint mode without reconstructing before switching datasets.
    QTimer::singleShot(0, [] {
        if (auto* dialog = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
            dialog->button(QMessageBox::No)->click();
        }
    });
    if (!QMetaObject::invokeMethod(manager.get(), "onPaintToggled", Q_ARG(bool, false))) return 15;
    if (manager->getPaintOverlayActor(0)) return 19;
    drainEvents(250);
    reset(stats);
    if (!QMetaObject::invokeMethod(manager.get(), "onImageTableDoubleClicked",
                                  Q_ARG(QTableWidgetItem*, ui.image_tw->item(1, 0)))) return 15;
    drainEvents(250);
    const Counts switchRenders = report("switch_image", stats, 0);
    const auto oldActors = image->getActors();
    const auto secondActors = manager->getImages()[1]->getActors();
    bool switched = manager->getCurrentVisualImageIndex() == 1;
    for (int i = 0; i < kViews; ++i) {
        const auto& ren = window.getRenderers()[i];
        switched &= !ren->HasViewProp(oldActors[i]) && ren->HasViewProp(secondActors[i]);
    }
    const bool switchThresholdCorrect = thresholdMatchesFullMask(*manager, *manager->getImages()[1]);
    std::printf("image_switch_matches=%d switch_threshold_matches=%d\n", switched, switchThresholdCorrect);

    if (app.arguments().contains("--verify-camera")) {
        const bool imageViewsValid = camerasHaveValidViewUp(window);
        const int warningsOnImageLoad = cameraWarnings.parallelViewUp;
        for (const auto& renderer : window.getRenderers()) {
            auto* camera = renderer->GetActiveCamera();
            camera->SetViewUp(camera->GetViewPlaneNormal());
        }
        if (!QMetaObject::invokeMethod(&window, "onResetCamera")) return 17;
        drainEvents(250);
        const bool resetViewsValid = camerasHaveValidViewUp(window);
        std::printf("camera_warnings_load=%d camera_warnings_reset=%d camera_views_valid=%d\n",
                    warningsOnImageLoad, cameraWarnings.parallelViewUp - warningsOnImageLoad,
                    imageViewsValid && resetViewsValid);
        if (cameraWarnings.parallelViewUp != 0 || !imageViewsValid || !resetViewsValid) return 17;
    }

    if (app.arguments().contains("--verify-ownership")) {
        if (!manager->deleteImage(0) || manager->getCurrentVisualImageIndex() != 0) return 19;
        manager->signalProjectToggled(true);
        drainEvents(150);
        if (!contourMatches(window, *mesh) || !manager->delete3Dmodel(0)) return 19;
        for (int view : kSliceViews) {
            auto* actors = window.getContourRenderers()[view]->GetActors();
            actors->InitTraversal();
            while (auto* actor = actors->GetNextActor()) {
                auto* algorithm = actor->GetMapper() ? actor->GetMapper()->GetInputAlgorithm() : nullptr;
                if (algorithm && algorithm->IsA("vtkCutter")) return 19;
            }
        }
        if (!manager->deleteImage(0) || manager->getCurrentVisualImageIndex() != -1 ||
            manager->getThresholdOverlayActor(0) || manager->getPaintOverlayActor(0) ||
            manager->isPaintActive()) return 19;
        for (int view = 0; view < kViews; ++view) {
            if (window.getRenderers()[view]->HasViewProp(secondActors[view])) return 19;
        }
        if (!QMetaObject::invokeMethod(&window, "onUpdateSlice", Q_ARG(int, 0))) return 19;
        drainEvents(250);
        std::puts("image_and_contour_cleanup=1");

        const auto writeFixture = [&](const char* name, const QByteArray& content) {
            QFile file(dir.filePath(name));
            return file.open(QIODevice::WriteOnly) && file.write(content) == content.size();
        };
        if (!writeFixture("points.json", R"({"Landmark":{"Points":[[1,2,3]]}})") ||
            !writeFixture("bad-points.json", R"({"Landmark":{"Points":[[1,2,3],[1,null,3]]}})") ||
            !writeFixture("matrix.json", R"({"Transform":{"Frame":[[1,0,0,0],[0,1,0,0],[0,0,1,0],[0,0,0,1]]}})") ||
            !writeFixture("bad-matrix.json", R"({"Transform":{"Frame":[[null,0,0,0],[0,1,0,0],[0,0,1,0],[0,0,0,1]]}})")) return 20;
        if (manager->loadLandmark(dir.filePath("bad-points.json").toStdString()) ||
            !manager->getLandmarks().empty() ||
            manager->loadOmniTransform(dir.filePath("bad-matrix.json").toStdString()) ||
            !manager->getOmniTransforms().empty()) return 20;
        if (!manager->loadLandmark(dir.filePath("points.json").toStdString()) ||
            manager->getLandmarks().size() != 1 ||
            !manager->loadOmniTransform(dir.filePath("matrix.json").toStdString()) ||
            manager->getOmniTransforms().size() != 1) return 20;
        std::puts("strict_json_import=1");

        // No tracker is constructed. Differing raw and calibrated translations
        // catch accidental changes to the displayed matrix source or formatting.
        if (!manager->addTool(dir.filePath("synthetic.rom"))) return 28;
        auto* tool = manager->getTools().front();
        auto matrix = tool->getFinalMatrix();
        if (!matrix) return 28;
        matrix->Identity();
        matrix->SetElement(0, 3, 12.25);
        matrix->SetElement(1, 3, -5.5);
        TrackedTool sample{};
        sample.name = QString::fromStdString(tool->getName());
        sample.portHandle = 7;
        sample.matrix = Eigen::Matrix4d::Identity();
        sample.error = .125;
        sample.isVisible = true;
        const QVector<TrackedTool> frame{sample};
        if (!QMetaObject::invokeMethod(&window, "onUpdateNavigationInfo2DataManager",
                                       Q_ARG(QVector<TrackedTool>, frame))) return 28;
        auto* pos = ui.tool_tw->item(0, 7);
        if (!pos || pos->text() != "T:[12.25, -5.50, 0.00]" ||
            !pos->toolTip().contains("R1: [0.00, 1.00, 0.00, -5.50]") ||
            !ui.tool_tw->item(0,8) || ui.tool_tw->item(0,8)->text() != "7" ||
            !ui.tool_tw->item(0,9) || ui.tool_tw->item(0,9)->text() != "0.1250") return 28;
        std::puts("synthetic_tracking_display=1");
    }

    if (app.arguments().contains("--verify") &&
        (!untouchedSliceStable || burst[0] != 1 || burst[2] != 1 ||
         burst[1] != 0 || burst[3] != 0 || projected[0] == 0 ||
         projected[1] != 0 || projected[2] != 0 || projected[3] != 0 ||
         planes[1] != 1 || tracking != Counts{0, 1, 0, 0} ||
         !contourAppearanceMatches || !overlaysMatch)) {
        std::fprintf(stderr, "Render scheduling regression.\n");
        return 8;
    }
    if (app.arguments().contains("--verify-next") &&
        (!volumeTransferStable || windowLevel[1] != 0 || windowLevel[0] == 0 ||
         threshold[1] != 0 || threshold[0] == 0 || !thresholdCorrect ||
         repeatPaint != Counts{} || !paintStable ||
         singlePane != Counts{1, 0, 0, 0} ||
         std::any_of(restored.begin(), restored.end(), [](size_t n) { return n == 0; }) ||
         switchRenders != Counts{1, 1, 1, 1} || !switched || !switchThresholdCorrect)) {
        std::fprintf(stderr, "Display pipeline regression.\n");
        return 13;
    }
    return 0;
}

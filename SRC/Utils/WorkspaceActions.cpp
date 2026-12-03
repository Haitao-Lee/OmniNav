#include "WorkspaceActions.h"

#include <QBuffer>
#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QScopeGuard>
#include <QSysInfo>
#include <QtEndian>
#include <QXmlStreamReader>
#include <vtkCallbackCommand.h>
#include <vtkCellArray.h>
#include <vtkDataArray.h>
#include <vtkPointData.h>
#include <vtkIdTypeArray.h>
#include <vtkNew.h>
#include <vtkObjectFactory.h>
#include <vtkMatrix3x3.h>
#include <vtkVersion.h>
#include <vtkXMLPolyDataReader.h>
#include <vtkXMLPolyDataWriter.h>
#include <algorithm>
#include <cmath>
#include <limits>
#include <new>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#include <bcrypt.h>
#endif

namespace WorkspaceActions {
namespace {
constexpr char magic[] = "OmniNav workspace v1\n";
constexpr qint64 MiB = 1024 * 1024, maxManifest = 16 * MiB, maxMesh = 512 * MiB;
constexpr qint64 maxImage = 2LL * 1024 * MiB, maxFile = 8LL * 1024 * MiB;
bool fail(QString& error, const QString& why) { error = why; return false; }

bool number(QJsonValue v, double lo, double hi) {
    return v.isDouble() && std::isfinite(v.toDouble()) && v.toDouble() >= lo && v.toDouble() <= hi;
}
bool integer(QJsonValue v, int lo, int hi) {
    return number(v, lo, hi) && v.toDouble() == v.toInt();
}
bool tuple(QJsonValue v, int n, double lo, double hi) {
    if (!v.isArray() || v.toArray().size() != n) return false;
    for (const auto& x : v.toArray()) if (!number(x, lo, hi)) return false;
    return true;
}
bool textField(QJsonValue v) { return v.isString() && v.toString().size() < 32768; }
bool style(QJsonObject o) {
    return o["visible"].isBool() && number(o["opacity"], 0, 1) && tuple(o["color"], 3, 0, 1)
        && textField(o["name"]) && textField(o["orientation"]) && !o["orientation"].toString().isEmpty();
}
constexpr double big = std::numeric_limits<double>::max();

struct Grid { int extent[6]{}, type = 0; double spacing[3]{}, origin[3]{}; qint64 bytes = 0; };
bool grid(QJsonObject o, Grid& g) {
    auto extent = o["extent"].toArray(), spacing = o["spacing"].toArray(), origin = o["origin"].toArray();
    if (extent.size() != 6 || !tuple(spacing, 3, std::numeric_limits<double>::min(), big)
        || !tuple(origin, 3, -big, big) || !integer(o["scalar"], 0, 32)) return false;
    g.type = o["scalar"].toInt();
    switch (g.type) {
    case VTK_CHAR: case VTK_SIGNED_CHAR: case VTK_UNSIGNED_CHAR: g.bytes = 1; break;
    case VTK_SHORT: case VTK_UNSIGNED_SHORT: g.bytes = 2; break;
    case VTK_INT: case VTK_UNSIGNED_INT: case VTK_FLOAT: g.bytes = 4; break;
    case VTK_DOUBLE: case VTK_LONG_LONG: case VTK_UNSIGNED_LONG_LONG: g.bytes = 8; break;
    default: return false;
    }
    for (int i = 0; i < 3; ++i) {
        for (int j : {2*i, 2*i+1}) {
            if (!integer(extent[j], -1000000, 1000000)) return false;
            g.extent[j] = extent[j].toInt();
        }
        const int n = g.extent[2*i+1] - g.extent[2*i] + 1;
        if (n < 1 || g.bytes > maxImage / n) return false;
        g.bytes *= n;
        g.spacing[i] = spacing[i].toDouble(); g.origin[i] = origin[i].toDouble();
        for (int j : {2*i, 2*i+1}) if (!std::isfinite(g.origin[i]+g.extent[j]*g.spacing[i])) return false;
    }
    return true;
}

bool validManifest(const QJsonObject& m, QString& error) {
    const auto invalid = [&](const QString& field) {
        return fail(error, QStringLiteral("Invalid workspace field: %1").arg(field));
    };
    if (!integer(m["version"], 1, 1)) return invalid("version");
    for (const auto key : {"images","meshes","landmarks"})
        if (!m[key].isArray() || m[key].toArray().size() > 100000) return invalid(key);

    const auto images = m["images"].toArray();
    for (int i=0; i<images.size(); ++i) {
        const auto field = QStringLiteral("images[%1].").arg(i);
        const auto o = images[i].toObject();
        Grid g;
        if (!grid(o,g)) return invalid(field+"grid");
        for (const auto key : {"name","age","source","orientation"})
            if (!textField(o[key])) return invalid(field+key);
        if (o["orientation"].toString().isEmpty()) return invalid(field+"orientation");
        if (!o["checked"].isBool()) return invalid(field+"checked");
        const auto actors = o["actors"].toArray();
        if (actors.size()!=4) return invalid(field+"actors");
        for (const auto& v : actors) if (!v.isBool()) return invalid(field+"actors");
        const auto axes = o["axes"].toArray();
        if (axes.size()!=3) return invalid(field+"axes");
        for (const auto& mat : axes) if (!tuple(mat,16,-big,big)) return invalid(field+"axes");
    }
    const auto meshes = m["meshes"].toArray();
    for (int i=0; i<meshes.size(); ++i) {
        const auto field = QStringLiteral("meshes[%1].").arg(i);
        const auto o = meshes[i].toObject();
        if (!style(o)) return invalid(field+"appearance");
        if (!textField(o["source"])) return invalid(field+"source");
        if (!tuple(o["matrix"],16,-big,big)) return invalid(field+"matrix");
        if (!integer(o["points"],1,50000000)) return invalid(field+"points");
        if (!integer(o["cells"],0,50000000)) return invalid(field+"cells");
    }
    const auto landmarks = m["landmarks"].toArray();
    for (int i=0; i<landmarks.size(); ++i) {
        const auto field = QStringLiteral("landmarks[%1].").arg(i);
        const auto o = landmarks[i].toObject();
        if (!style(o)) return invalid(field+"appearance");
        if (!number(o["radius"],0.1,100)) return invalid(field+"radius");
        if (!tuple(o["xyz"],3,-big,big)) return invalid(field+"xyz");
        if (!tuple(o["matrix"],16,-big,big)) return invalid(field+"matrix");
    }

    const auto d = m["display"].toObject();
    for (const auto key : {"active","selected"})
        if (!integer(d[key],-1,images.size()-1)) return invalid(QStringLiteral("display.")+key);
    if (!integer(d["opacity"],0,100)) return invalid("display.opacity");
    if (!integer(d["layout"],0,32)) return invalid("display.layout");
    if (!integer(d["maxView"],0,4)) return invalid("display.maxView");
    if (!integer(d["crosshair"],0,2)) return invalid("display.crosshair");
    for (const auto key : {"volume","contours","planes"})
        if (!d[key].isBool()) return invalid(QStringLiteral("display.")+key);
    if (!textField(d["orientation"])) return invalid("display.orientation");
    for (const auto key : {"top","bottom"})
        if (!tuple(d[key],3,0,1)) return invalid(QStringLiteral("display.")+key);
    if (!tuple(d["profile"],10,0,1)) return invalid("display.profile");
    if (!tuple(d["center"],3,-big,big)) return invalid("display.center");
    const auto lines = d["lines"].toArray();
    if (!d["lines"].isArray() || lines.size()>64) return invalid("display.lines");
    for (const auto& line : lines) if (!tuple(line,3,-big,big)) return invalid("display.lines");
    const auto levels = d["levels"].toArray(), slices = d["slices"].toArray();
    if (levels.size()!=4) return invalid("display.levels");
    for (const auto& x : levels) if (!integer(x,-1000000,1000000)) return invalid("display.levels");
    if (levels[0].toInt()>levels[1].toInt() || levels[2].toInt()>levels[3].toInt()) return invalid("display.levels");
    if (slices.size()!=3) return invalid("display.slices");
    for (const auto& x : slices) if (!integer(x,0,2000000)) return invalid("display.slices");
    if (d["active"].toInt() >= 0) {
        Grid g;
        if (!grid(images[d["active"].toInt()].toObject(),g)) return invalid("display.active");
        const int axes[] = {2,1,0};
        for (int i=0; i<3; ++i)
            if (slices[i].toInt()>g.extent[2*axes[i]+1]-g.extent[2*axes[i]])
                return invalid(QStringLiteral("display.slices[%1]").arg(i));
    }
    const auto cameras = d["cameras"].toArray();
    if (cameras.size()!=4) return invalid("display.cameras");
    for (int i=0; i<cameras.size(); ++i) {
        const auto field = QStringLiteral("display.cameras[%1].").arg(i);
        const auto c = cameras[i].toObject();
        if (!tuple(c["position"],3,-big,big)) return invalid(field+"position");
        if (!tuple(c["focus"],3,-big,big) || c["position"]==c["focus"]) return invalid(field+"focus");
        if (!tuple(c["up"],3,-1,1)) return invalid(field+"up");
        const auto clip = c["clip"].toArray();
        if (!tuple(c["clip"],2,0,big) || clip[0].toDouble()>=clip[1].toDouble()) return invalid(field+"clip");
        if (!c["parallel"].isBool()) return invalid(field+"parallel");
        if (!number(c["scale"],std::numeric_limits<double>::min(),big)) return invalid(field+"scale");
        if (!number(c["angle"],0.01,179)) return invalid(field+"angle");
    }
    return true;
}

// The file format requires SHA-256 regardless of the available provider.
// Keep small metadata and the sequence footer on Qt's original path.
QByteArray blockDigest(const char* data, qint64 size) {
#ifdef Q_OS_WIN
    if (size >= 64 * 1024 && size <= (std::numeric_limits<ULONG>::max)()) {
        BCRYPT_ALG_HANDLE provider = nullptr;
        if (BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&provider, BCRYPT_SHA256_ALGORITHM, nullptr, 0))) {
            const auto close = qScopeGuard([&] { BCryptCloseAlgorithmProvider(provider, 0); });
            BCRYPT_HASH_HANDLE hash = nullptr;
            if (BCRYPT_SUCCESS(BCryptCreateHash(provider, &hash, nullptr, 0, nullptr, 0, 0))) {
                const auto destroy = qScopeGuard([&] { BCryptDestroyHash(hash); });
                QByteArray result(32, Qt::Uninitialized);
                // CNG declares its read-only input as PUCHAR.
                auto* input = reinterpret_cast<PUCHAR>(const_cast<char*>(data));
                if (BCRYPT_SUCCESS(BCryptHashData(hash, input, static_cast<ULONG>(size), 0)) &&
                    BCRYPT_SUCCESS(BCryptFinishHash(hash, reinterpret_cast<PUCHAR>(result.data()), 32, 0)))
                    return result;
            }
        }
    }
#endif
    QCryptographicHash hash(QCryptographicHash::Sha256);
    for (qint64 i = 0; i < size;) {
        const int chunk = static_cast<int>(std::min(MiB, size-i));
        hash.addData(data+i, chunk);
        i += chunk;
    }
    return hash.result();
}

// Each block is length + SHA-256 + bytes. Check size against its role and
// remaining file bytes before allocating; never derive paths from the manifest.
bool put(QIODevice& out, QCryptographicHash& sequence, const char* data, qint64 n) {
    if (n<=0 || n>maxFile || out.pos()>maxFile-n-40) return false;
    const quint64 length = qToLittleEndian(static_cast<quint64>(n));
    const auto digest=blockDigest(data,n);
    sequence.addData(reinterpret_cast<const char*>(&length),8); sequence.addData(digest);
    return out.write(reinterpret_cast<const char*>(&length),8)==8 && out.write(digest)==32 && out.write(data,n)==n;
}
struct Block { qint64 size; QByteArray digest; };
bool header(QFile& in, QCryptographicHash& sequence, qint64 limit, Block& b) {
    quint64 n=0;
    if (in.read(reinterpret_cast<char*>(&n),8)!=8) return false;
    sequence.addData(reinterpret_cast<const char*>(&n),8);
    n=qFromLittleEndian(n);
    b.digest=in.read(32);
    if (!n || n>static_cast<quint64>(limit) || b.digest.size()!=32 || in.size()-in.pos()<static_cast<qint64>(n)) return false;
    sequence.addData(b.digest); b.size=static_cast<qint64>(n); return true;
}
bool take(QFile& in, const Block& b, char* dst) {
    for (qint64 i=0;i<b.size;) {
        const int k=static_cast<int>(std::min(MiB,b.size-i));
        if (in.read(dst+i,k)!=k) return false;
        i+=k;
    }
    return blockDigest(dst,b.size)==b.digest;
}
bool arrayBlock(QFile& in, QCryptographicHash& sequence, qint64 limit, QByteArray& bytes) {
    Block b; if (!header(in,sequence,limit,b)) return false;
    bytes.resize(static_cast<int>(b.size)); return take(in,b,bytes.data());
}

#if VTK_MAJOR_VERSION == 8
// VTK 8's public string accessors copy the whole XML document. Use the
// one-shot filter's own storage; no borrowed view outlives its filter.
class MeshReader final : public vtkXMLPolyDataReader {
public:
    static MeshReader* New();
    vtkTypeMacro(MeshReader, vtkXMLPolyDataReader);
    bool load(QFile& file, QCryptographicHash& sequence, QByteArray& view) {
        Block block;
        if (!header(file, sequence, maxMesh, block)) return false;
        InputString.resize(static_cast<size_t>(block.size));
        if (!take(file, block, InputString.data())) return false;
        view = QByteArray::fromRawData(InputString.data(), static_cast<int>(block.size));
        return true;
    }
};
vtkStandardNewMacro(MeshReader);

class MeshWriter final : public vtkXMLPolyDataWriter {
public:
    static MeshWriter* New();
    vtkTypeMacro(MeshWriter, vtkXMLPolyDataWriter);
    const std::string& bytes() const { return OutputString; }
};
vtkStandardNewMacro(MeshWriter);
#else
using MeshReader = vtkXMLPolyDataReader;
using MeshWriter = vtkXMLPolyDataWriter;
#endif

template<class T> QJsonArray array(const T* p,int n) {
    QJsonArray a; for(int i=0;i<n;++i) a.append(p[i]); return a;
}
bool validMesh(vtkPolyData* mesh) {
    if (!mesh || !mesh->GetPoints() || mesh->GetNumberOfPoints()<1 ||
        mesh->GetNumberOfPoints()>50000000 || mesh->GetNumberOfCells()>50000000) return false;
    for (vtkIdType i=0;i<mesh->GetNumberOfPoints();++i) {
        double p[3]; mesh->GetPoint(i,p);
        for(double x:p) if (!std::isfinite(x)) return false;
    }
    for (auto* cells : {mesh->GetVerts(),mesh->GetLines(),mesh->GetPolys(),mesh->GetStrips()}) {
        if (!cells) continue;
        auto* a=cells->GetData(); const vtkIdType end=a->GetNumberOfValues();
        vtkIdType i=0, count=0;
        while(i<end) {
            const auto n=a->GetValue(i++);
            if(n<1 || n>end-i) return false;
            for(vtkIdType j=0;j<n;++j) { const auto id=a->GetValue(i++); if(id<0 || id>=mesh->GetNumberOfPoints()) return false; }
            ++count;
        }
        if (count!=cells->GetNumberOfCells()) return false;
    }
    return true;
}

bool meshEnvelope(const QByteArray& bytes, QJsonObject expected) {
    // Let Qt decode the XML incrementally rather than feeding it the full
    // base64 document at once. The buffer shares the existing read-only bytes.
    QBuffer input;
    input.setData(bytes);
    if (!input.open(QIODevice::ReadOnly)) return false;
    QXmlStreamReader xml(&input);
    int files=0, pieces=0;
    while (!xml.atEnd()) {
        xml.readNext();
        if (xml.tokenType()==QXmlStreamReader::DTD || xml.tokenType()==QXmlStreamReader::EntityReference) return false;
        if (!xml.isStartElement()) continue;
        const auto attrs=xml.attributes();
        if (attrs.hasAttribute("Source") || attrs.hasAttribute("source") || attrs.hasAttribute("compressor")) return false;
        if (xml.name()=="VTKFile" && (++files!=1 || attrs.value("type")!="PolyData")) return false;
        if (xml.name()=="Piece") {
            if (++pieces!=1) return false;
            qint64 cells=0;
            for (auto field: {"NumberOfPoints","NumberOfVerts","NumberOfLines","NumberOfStrips","NumberOfPolys"}) {
                bool ok=false; auto n=attrs.value(field).toLongLong(&ok);
                if (!ok || n<0 || n>50000000) return false;
                if (QString::fromLatin1(field)=="NumberOfPoints") {
                    if(n!=expected["points"].toInt() || n>bytes.size()/3) return false;
                } else cells+=n;
            }
            if(cells!=expected["cells"].toInt()) return false;
        }
    }
    return !xml.hasError() && files==1 && pieces==1;
}
}

bool save(const QString& path,const Scene& scene,QString& error) try {
    error.clear();
    if(QSysInfo::ByteOrder!=QSysInfo::LittleEndian) return fail(error,"Unsupported workspace byte order.");
    QFileInfo target(path);
    if(target.isSymLink()) return fail(error,"Choose a workspace file, not a link.");
    if(target.exists()) {
        QFile old(path);
        if(!old.open(QIODevice::ReadOnly) || old.read(sizeof(magic)-1)!=magic)
            return fail(error,"Refusing to replace a file that is not an OmniNav workspace.");
    }
    QJsonObject m=scene.manifest;
    auto images=m["images"].toArray(), meshes=m["meshes"].toArray();
    if(scene.images.size()!=static_cast<size_t>(images.size()) || scene.meshes.size()!=static_cast<size_t>(meshes.size()))
        return fail(error,"The item list is incomplete.");
    std::vector<Grid> grids;
    for(int i=0;i<images.size();++i) {
        auto* img=scene.images[i].GetPointer();
        if(!img || !img->GetPointData()->GetScalars() || img->GetNumberOfScalarComponents()!=1)
            return fail(error,"An image has no scalar volume.");
#if VTK_MAJOR_VERSION >= 9
        if (!img->GetDirectionMatrix()->IsIdentity()) return fail(error,"Unsupported non-axis-aligned image.");
#endif
        auto o=images[i].toObject(); o["extent"]=array(img->GetExtent(),6); o["spacing"]=array(img->GetSpacing(),3);
        o["origin"]=array(img->GetOrigin(),3); o["scalar"]=img->GetScalarType(); images[i]=o;
        Grid g; if(!grid(o,g) || img->GetPointData()->GetScalars()->GetNumberOfTuples()!=img->GetNumberOfPoints()
            || !img->GetScalarPointer()) return fail(error,"An image has invalid geometry, size or scalar storage.");
        grids.push_back(g);
    }
    for(int i=0;i<meshes.size();++i) {
        auto* mesh=scene.meshes[i].GetPointer();
        if(!validMesh(mesh)) return fail(error,"A mesh has missing or invalid geometry.");
        auto o=meshes[i].toObject(); o["points"]=int(mesh->GetNumberOfPoints()); o["cells"]=int(mesh->GetNumberOfCells()); meshes[i]=o;
    }
    m["images"]=images; m["meshes"]=meshes;
    if(!validManifest(m,error)) return false;
    const auto json=QJsonDocument(m).toJson(QJsonDocument::Compact);
    QCryptographicHash sequence(QCryptographicHash::Sha256);
    QSaveFile out(path); out.setDirectWriteFallback(false);
    if(json.size()>maxManifest || !out.open(QIODevice::WriteOnly) || out.write(magic,sizeof(magic)-1)!=sizeof(magic)-1 ||
        !put(out,sequence,json.constData(),json.size())) return fail(error,"Cannot stage the workspace manifest. Existing files were not replaced.");
    for(size_t i=0;i<grids.size();++i)
        if(!put(out,sequence,static_cast<const char*>(scene.images[i]->GetScalarPointer()),grids[i].bytes)) return fail(error,"Cannot write the full image payload.");
    for (const auto& mesh : scene.meshes) {
        vtkNew<MeshWriter> writer; writer->SetInputData(mesh);
        writer->SetDataModeToBinary(); writer->SetCompressor(nullptr); writer->WriteToOutputStringOn();
        if(!writer->Write() || writer->GetErrorCode()) return fail(error,"Cannot encode a mesh.");
#if VTK_MAJOR_VERSION == 8
        const auto& bytes = writer->bytes();
#else
        const auto bytes = writer->GetOutputString();
#endif
        if(bytes.size()>maxMesh || !put(out,sequence,bytes.data(),bytes.size())) return fail(error,"Cannot write the full mesh payload.");
    }
    if(out.pos()>maxFile-32 || out.write(sequence.result())!=32 || !out.commit()) return fail(error,out.errorString());
    return true;
} catch(const std::bad_alloc&) { return fail(error,"Not enough memory to save the workspace."); }

bool read(const QString& path,Scene& result,QString& error) try {
    error.clear();
    QFile in(path);
    if(QSysInfo::ByteOrder!=QSysInfo::LittleEndian || !in.open(QIODevice::ReadOnly) || in.size()>maxFile ||
       in.read(sizeof(magic)-1)!=magic) return fail(error,"Not a supported OmniNav workspace.");
    QByteArray json;
    QCryptographicHash sequence(QCryptographicHash::Sha256);
    if(!arrayBlock(in,sequence,maxManifest,json)) return fail(error,"Incomplete or damaged manifest.");
    Scene next; next.manifest=QJsonDocument::fromJson(json).object();
    if(!validManifest(next.manifest,error)) return false;
    for (const auto& item:next.manifest["images"].toArray()) {
        Grid g; Block b;
        if(!grid(item.toObject(),g) || !header(in,sequence,maxImage,b) || b.size!=g.bytes) return fail(error,"Invalid image payload length.");
        auto img=vtkSmartPointer<vtkImageData>::New(); img->SetExtent(g.extent); img->SetSpacing(g.spacing); img->SetOrigin(g.origin);
        img->AllocateScalars(g.type,1);
        if(!img->GetScalarPointer() || !take(in,b,static_cast<char*>(img->GetScalarPointer()))) return fail(error,"Incomplete or damaged image.");
        next.images.push_back(img);
    }
    for(const auto& item:next.manifest["meshes"].toArray()) {
        vtkNew<MeshReader> reader;
        QByteArray bytes; auto o=item.toObject();
#if VTK_MAJOR_VERSION == 8
        const bool loaded = reader->load(in, sequence, bytes);
#else
        const bool loaded = arrayBlock(in, sequence, maxMesh, bytes);
#endif
        if(!loaded || !meshEnvelope(bytes,o)) return fail(error,"Incomplete or invalid embedded mesh.");
        reader->ReadFromInputStringOn();
#if VTK_MAJOR_VERSION != 8
        reader->SetInputString(bytes.toStdString());
        bytes.clear();
#endif
        bool vtkError=false; vtkNew<vtkCallbackCommand> observer; observer->SetClientData(&vtkError);
        observer->SetCallback([](vtkObject*,unsigned long,void* p,void*){*static_cast<bool*>(p)=true;});
        reader->AddObserver(vtkCommand::ErrorEvent,observer); reader->Update();
        auto* mesh=reader->GetOutput();
        if(vtkError || reader->GetErrorCode() || !validMesh(mesh) || mesh->GetNumberOfPoints()!=o["points"].toInt() ||
            mesh->GetNumberOfCells()!=o["cells"].toInt()) return fail(error,"Cannot decode embedded mesh geometry.");
        next.meshes.push_back(mesh);
    }
    if(in.read(32)!=sequence.result() || !in.atEnd()) return fail(error,"Missing or incorrect workspace footer.");
    result=std::move(next); return true;
} catch(const std::bad_alloc&) { return fail(error,"Not enough memory to open the workspace."); }
} // namespace WorkspaceActions

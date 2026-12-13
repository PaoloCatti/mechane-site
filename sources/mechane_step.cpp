// Mechane's STEP reader (slice B2), over Open CASCADE Technology 8. See mechane_step.h.

#include "mechane_step.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <exception>
#include <map>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>

#include <BRepBndLib.hxx>
#include <BRepMesh_IncrementalMesh.hxx>
#include <Message_ProgressIndicator.hxx>
#include <Message_ProgressScope.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <NCollection_Sequence.hxx>
#include <Poly_Triangulation.hxx>
#include <Quantity_ColorRGBA.hxx>
#include <STEPCAFControl_Reader.hxx>
#include <Standard_Failure.hxx>
#include <TCollection_AsciiString.hxx>
#include <TCollection_ExtendedString.hxx>
#include <TDF_Label.hxx>
#include <TDF_Tool.hxx>
#include <TDataStd_Name.hxx>
#include <TDocStd_Document.hxx>
#include <TopExp_Explorer.hxx>
#include <TopLoc_Location.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Face.hxx>
#include <UnitsMethods_LengthUnit.hxx>
#include <XCAFApp_Application.hxx>
#include <XCAFDoc_ColorTool.hxx>
#include <XCAFDoc_DocumentTool.hxx>
#include <XCAFDoc_ShapeTool.hxx>
#include <gp_Trsf.hxx>

namespace {

struct Group {
  bool hasColor = false;
  float color[4] = {0, 0, 0, 1};
  std::vector<uint32_t> indices;
};

struct Mesh {
  std::vector<float> positions;
  std::vector<float> normals;
  std::vector<Group> groups;
};

struct Node {
  std::string name;
  int32_t parent = -1;
  double transform[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
  int32_t mesh = -1;
};

void say(char *message, size_t size, const char *text) {
  if (message != nullptr && size > 0) std::snprintf(message, size, "%s", text);
}

std::string utf8(const TCollection_ExtendedString &text) {
  std::string out(static_cast<size_t>(text.LengthOfCString()) + 1, '\0');
  char *buffer = out.data();
  const int length = text.ToUTF8CString(buffer);
  out.resize(static_cast<size_t>(length));
  return out;
}

std::string nameOf(const TDF_Label &label) {
  Handle(TDataStd_Name) name;
  return label.FindAttribute(TDataStd_Name::GetID(), name) ? utf8(name->Get()) : std::string();
}

/// An assembly deeper than this, or with more nodes, is not a machine but a file made to exhaust the Mac.
constexpr int kMaximumDepth = 64;
constexpr size_t kMaximumNodes = 1000000;

struct Colour {
  bool known = false;
  float rgba[4] = {0, 0, 0, 1};
};

Colour colourOf(const Handle(XCAFDoc_ColorTool) &colours, const TDF_Label &label) {
  Colour out;
  Quantity_ColorRGBA rgba;
  if (!colours->GetColor(label, XCAFDoc_ColorSurf, rgba) && !colours->GetColor(label, XCAFDoc_ColorGen, rgba)) return out;
  double r, g, b;
  rgba.GetRGB().Values(r, g, b, Quantity_TOC_sRGB);
  out.known = true;
  out.rgba[0] = static_cast<float>(r);
  out.rgba[1] = static_cast<float>(g);
  out.rgba[2] = static_cast<float>(b);
  out.rgba[3] = rgba.Alpha();
  return out;
}

/// A part to mesh: its label, and the colour its instance gives it where its faces and the part give none.
struct PartUse {
  TDF_Label label;
  Colour instance;
};

/// Reads the document's tree into nodes, and the parts to mesh, each once a colour.
class Reader {
 public:
  Reader(const Handle(XCAFDoc_ColorTool) &colours, double metres) : colours_(colours), metres_(metres) {}

  void add(const TDF_Label &label, int32_t parent, const TopLoc_Location &location, Colour inherited, int depth,
           std::vector<Node> &nodes) {
    if (depth > kMaximumDepth) throw std::runtime_error("The assembly is nested too deep.");
    if (nodes.size() >= kMaximumNodes) throw std::runtime_error("The assembly has too many parts.");
    Node node;
    node.parent = parent;
    node.name = nameOf(label);
    place(location, node.transform);
    // An instance's own colour, as SolidWorks and others write it, passes to what it holds.
    const Colour own = colourOf(colours_, label);
    if (own.known) inherited = own;
    TDF_Label part = label;
    TDF_Label referred;
    if (XCAFDoc_ShapeTool::IsReference(label) && XCAFDoc_ShapeTool::GetReferredShape(label, referred)) {
      part = referred;
      if (node.name.empty()) node.name = nameOf(referred);
    }
    const int32_t index = static_cast<int32_t>(nodes.size());
    nodes.push_back(node);
    if (XCAFDoc_ShapeTool::IsAssembly(part)) {
      NCollection_Sequence<TDF_Label> components;
      XCAFDoc_ShapeTool::GetComponents(part, components, false);
      for (const TDF_Label &component : components) {
        add(component, index, XCAFDoc_ShapeTool::GetLocation(component), inherited, depth + 1, nodes);
      }
    } else {
      nodes[static_cast<size_t>(index)].mesh = meshFor(part, inherited);
    }
  }

  const std::vector<PartUse> &parts() const { return parts_; }

 private:
  /// A part's mesh, shared by every node that uses it in the same colour.
  int32_t meshFor(const TDF_Label &part, const Colour &instance) {
    TCollection_AsciiString entry;
    TDF_Tool::Entry(part, entry);
    char colour[64] = "";
    if (instance.known) {
      std::snprintf(colour, sizeof(colour), " %.4f %.4f %.4f %.4f", instance.rgba[0], instance.rgba[1],
                    instance.rgba[2], instance.rgba[3]);
    }
    const std::string key = std::string(entry.ToCString()) + colour;
    const auto found = known_.find(key);
    if (found != known_.end()) return found->second;
    const auto index = static_cast<int32_t>(parts_.size());
    parts_.push_back(PartUse{part, instance});
    known_[key] = index;
    return index;
  }

  void place(const TopLoc_Location &location, double out[16]) const {
    const gp_Trsf trsf = location.Transformation();
    for (int column = 0; column < 3; column++) {
      for (int row = 0; row < 3; row++) out[column * 4 + row] = trsf.Value(row + 1, column + 1);
      out[column * 4 + 3] = 0;
    }
    for (int row = 0; row < 3; row++) out[12 + row] = trsf.Value(row + 1, 4) * metres_;
    out[15] = 1;
  }

  Handle(XCAFDoc_ColorTool) colours_;
  double metres_;
  std::vector<PartUse> parts_;
  std::map<std::string, int32_t> known_;
};

/// Progress out and cancel in, from 0 to 1 across the whole read: Open CASCADE's transfer, then the meshing.
class Progress : public Message_ProgressIndicator {
 public:
  Progress(MXStepProgress callback, void *context) : callback_(callback), context_(context) {}

  /// Reports `fraction`, and says whether to stop.
  bool report(double fraction) {
    if (callback_ != nullptr && callback_(context_, fraction) != 0) cancelled_ = true;
    return cancelled_;
  }

  bool cancelled() const { return cancelled_; }
  void setSpan(double from, double to) {
    from_ = from;
    to_ = to;
  }

  bool UserBreak() override { return cancelled_; }

  void Show(const Message_ProgressScope &, const bool) override { report(from_ + GetPosition() * (to_ - from_)); }

 private:
  MXStepProgress callback_;
  void *context_;
  bool cancelled_ = false;
  double from_ = 0;
  double to_ = 1;
};

/// Closes the document whatever happens, so Open CASCADE's session does not keep it.
struct OpenDocument {
  Handle(XCAFApp_Application) app;
  Handle(TDocStd_Document) doc;
  ~OpenDocument() {
    if (!doc.IsNull() && doc->IsOpened()) app->Close(doc);
  }
};

/// The colour of a face, else of its part, else of the instance, as the file gives it.
bool colourOf(const Handle(XCAFDoc_ColorTool) &colours, const TopoDS_Face &face, const PartUse &use, float out[4]) {
  Quantity_ColorRGBA rgba;
  if (colours->GetColor(face, XCAFDoc_ColorSurf, rgba)) {
    double r, g, b;
    rgba.GetRGB().Values(r, g, b, Quantity_TOC_sRGB);
    out[0] = static_cast<float>(r);
    out[1] = static_cast<float>(g);
    out[2] = static_cast<float>(b);
    out[3] = rgba.Alpha();
    return true;
  }
  Colour found = colourOf(colours, use.label);
  if (!found.known) found = use.instance;
  if (!found.known) return false;
  std::memcpy(out, found.rgba, sizeof(found.rgba));
  return true;
}

/// Meshes a part: every face's triangles in the part's own frame, grouped by colour, lengths in metres.
Mesh mesh(const PartUse &use, const Handle(XCAFDoc_ColorTool) &colours, double deflection, double metres) {
  Mesh out;
  const TopoDS_Shape shape = XCAFDoc_ShapeTool::GetShape(use.label);
  BRepMesh_IncrementalMesh mesher(shape, deflection, false, 0.5, true);
  std::map<std::string, size_t> groups;
  for (TopExp_Explorer faces(shape, TopAbs_FACE); faces.More(); faces.Next()) {
    const TopoDS_Face face = TopoDS::Face(faces.Current());
    TopLoc_Location location;
    const Handle(Poly_Triangulation) triangles = BRep_Tool::Triangulation(face, location);
    if (triangles.IsNull() || triangles->NbTriangles() == 0) continue;
    if (!triangles->HasNormals()) triangles->ComputeNormals();
    const gp_Trsf trsf = location.Transformation();
    const bool reversed = face.Orientation() == TopAbs_REVERSED;

    float colour[4] = {0, 0, 0, 1};
    const bool hasColour = colourOf(colours, face, use, colour);
    char key[64];
    std::snprintf(key, sizeof(key), "%d %.4f %.4f %.4f %.4f", hasColour ? 1 : 0, colour[0], colour[1], colour[2], colour[3]);
    auto group = groups.find(key);
    if (group == groups.end()) {
      Group made;
      made.hasColor = hasColour;
      std::memcpy(made.color, colour, sizeof(colour));
      out.groups.push_back(made);
      group = groups.emplace(key, out.groups.size() - 1).first;
    }
    Group &target = out.groups[group->second];

    const auto first = static_cast<uint32_t>(out.positions.size() / 3);
    for (int i = 1; i <= triangles->NbNodes(); i++) {
      const gp_Pnt point = triangles->Node(i).Transformed(trsf);
      out.positions.push_back(static_cast<float>(point.X() * metres));
      out.positions.push_back(static_cast<float>(point.Y() * metres));
      out.positions.push_back(static_cast<float>(point.Z() * metres));
      gp_Dir normal = triangles->Normal(i).Transformed(trsf);
      if (reversed) normal.Reverse();
      out.normals.push_back(static_cast<float>(normal.X()));
      out.normals.push_back(static_cast<float>(normal.Y()));
      out.normals.push_back(static_cast<float>(normal.Z()));
    }
    for (int i = 1; i <= triangles->NbTriangles(); i++) {
      int a, b, c;
      triangles->Triangle(i).Get(a, b, c);
      // A reversed face's triangles turn the other way, so they face out.
      if (reversed) std::swap(b, c);
      target.indices.push_back(first + static_cast<uint32_t>(a - 1));
      target.indices.push_back(first + static_cast<uint32_t>(b - 1));
      target.indices.push_back(first + static_cast<uint32_t>(c - 1));
    }
  }
  return out;
}

}  // namespace

struct MXStepModel {
  std::vector<Node> nodes;
  std::vector<Mesh> meshes;
  /// Parts that could not be meshed: left out, their nodes kept.
  int32_t skipped = 0;
};

extern "C" MX_EXPORT MXStepModel *mx_step_read(const char *path, MXStepProgress callback, void *context, char *message,
                                               size_t messageSize) {
  // Open CASCADE keeps shared state (its session, its static settings): one read at a time.
  static std::mutex one;
  const std::lock_guard<std::mutex> turn(one);
  Handle(Progress) progress = new Progress(callback, context);
  try {
    OpenDocument open{XCAFApp_Application::GetApplication(), Handle(TDocStd_Document)()};
    open.app->NewDocument("MDTV-XCAF", open.doc);
    STEPCAFControl_Reader reader;
    reader.SetNameMode(true);
    reader.SetColorMode(true);
    if (progress->report(0)) {
      say(message, messageSize, "Cancelled.");
      return nullptr;
    }
    if (reader.ReadFile(path) != IFSelect_RetDone) {
      say(message, messageSize, "The file could not be read as STEP.");
      return nullptr;
    }
    // Reading the file is a third of the work, turning it into shapes another, meshing the last.
    progress->setSpan(0.33, 0.66);
    const bool transferred = reader.Transfer(open.doc, progress->Start());
    if (progress->cancelled()) {
      say(message, messageSize, "Cancelled.");
      return nullptr;
    }
    if (!transferred) {
      say(message, messageSize, "The file's shapes could not be read.");
      return nullptr;
    }
    // Lengths are in the document's unit, which the reader takes from the file: in metres from here on.
    double metres = 0.001;
    if (!XCAFDoc_DocumentTool::GetLengthUnit(open.doc, metres, UnitsMethods_LengthUnit_Meter) || metres <= 0) metres = 0.001;

    const Handle(XCAFDoc_ShapeTool) shapes = XCAFDoc_DocumentTool::ShapeTool(open.doc->Main());
    const Handle(XCAFDoc_ColorTool) colours = XCAFDoc_DocumentTool::ColorTool(open.doc->Main());
    NCollection_Sequence<TDF_Label> roots;
    shapes->GetFreeShapes(roots);
    if (roots.IsEmpty()) {
      say(message, messageSize, "The file holds no shapes.");
      return nullptr;
    }

    auto model = std::make_unique<MXStepModel>();
    Reader tree(colours, metres);
    Bnd_Box box;
    for (const TDF_Label &root : roots) {
      tree.add(root, -1, TopLoc_Location(), Colour(), 0, model->nodes);
      BRepBndLib::Add(XCAFDoc_ShapeTool::GetShape(root), box);
    }
    // Meshed finely enough to look smooth at the model's size: a thousandth of its diagonal.
    const double deflection = box.IsVoid() ? 0.1 : std::max(std::sqrt(box.SquareExtent()) * 0.001, 1e-6);
    const auto &parts = tree.parts();
    for (size_t i = 0; i < parts.size(); i++) {
      if (progress->report(0.66 + 0.34 * static_cast<double>(i) / static_cast<double>(parts.size()))) {
        say(message, messageSize, "Cancelled.");
        return nullptr;
      }
      // A part whose faces cannot be meshed is left out, not the whole model.
      try {
        model->meshes.push_back(mesh(parts[i], colours, deflection, metres));
      } catch (...) {
        model->meshes.push_back(Mesh());
        model->skipped += 1;
      }
    }
    progress->report(1);
    return model.release();
  } catch (const std::exception &failure) {
    say(message, messageSize, failure.what());
  } catch (...) {
    say(message, messageSize, "The STEP reader failed.");
  }
  return nullptr;
}

extern "C" MX_EXPORT void mx_step_free(MXStepModel *model) { delete model; }

extern "C" MX_EXPORT int32_t mx_step_skipped_count(const MXStepModel *model) { return model->skipped; }

extern "C" MX_EXPORT int32_t mx_step_node_count(const MXStepModel *model) { return static_cast<int32_t>(model->nodes.size()); }

extern "C" MX_EXPORT const char *mx_step_node_name(const MXStepModel *model, int32_t node) {
  return model->nodes[static_cast<size_t>(node)].name.c_str();
}

extern "C" MX_EXPORT int32_t mx_step_node_parent(const MXStepModel *model, int32_t node) {
  return model->nodes[static_cast<size_t>(node)].parent;
}

extern "C" MX_EXPORT void mx_step_node_transform(const MXStepModel *model, int32_t node, double out[16]) {
  std::memcpy(out, model->nodes[static_cast<size_t>(node)].transform, sizeof(double) * 16);
}

extern "C" MX_EXPORT int32_t mx_step_node_mesh(const MXStepModel *model, int32_t node) {
  return model->nodes[static_cast<size_t>(node)].mesh;
}

extern "C" MX_EXPORT int32_t mx_step_mesh_count(const MXStepModel *model) { return static_cast<int32_t>(model->meshes.size()); }

extern "C" MX_EXPORT int32_t mx_step_mesh_vertex_count(const MXStepModel *model, int32_t mesh) {
  return static_cast<int32_t>(model->meshes[static_cast<size_t>(mesh)].positions.size() / 3);
}

extern "C" MX_EXPORT const float *mx_step_mesh_positions(const MXStepModel *model, int32_t mesh) {
  return model->meshes[static_cast<size_t>(mesh)].positions.data();
}

extern "C" MX_EXPORT const float *mx_step_mesh_normals(const MXStepModel *model, int32_t mesh) {
  return model->meshes[static_cast<size_t>(mesh)].normals.data();
}

extern "C" MX_EXPORT int32_t mx_step_mesh_group_count(const MXStepModel *model, int32_t mesh) {
  return static_cast<int32_t>(model->meshes[static_cast<size_t>(mesh)].groups.size());
}

extern "C" MX_EXPORT int32_t mx_step_mesh_group_index_count(const MXStepModel *model, int32_t mesh, int32_t group) {
  return static_cast<int32_t>(
      model->meshes[static_cast<size_t>(mesh)].groups[static_cast<size_t>(group)].indices.size());
}

extern "C" MX_EXPORT const uint32_t *mx_step_mesh_group_indices(const MXStepModel *model, int32_t mesh, int32_t group) {
  return model->meshes[static_cast<size_t>(mesh)].groups[static_cast<size_t>(group)].indices.data();
}

extern "C" MX_EXPORT int mx_step_mesh_group_color(const MXStepModel *model, int32_t mesh, int32_t group, float out[4]) {
  const Group &found = model->meshes[static_cast<size_t>(mesh)].groups[static_cast<size_t>(group)];
  std::memcpy(out, found.color, sizeof(found.color));
  return found.hasColor ? 1 : 0;
}

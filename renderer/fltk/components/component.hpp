// The component registry of the FLTK renderer (internal header).
//
// Every rendered component is a Surface::Node: an FLTK widget, its child nodes and a Component object
// that knows how to create, update and lay out that widget. One file per group under components/
// registers its factories. Props are read by name from the component value, and the names come from
// the loaded library (the core binds positional arguments with it), so the same component serves the
// upstream library and the test library.
#pragma once
#include <initializer_list>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <FL/Fl.H>
#include <FL/Fl_Button.H>
#include <FL/Fl_Group.H>
#include <FL/fl_draw.H>

#include "../openui_fltk.hpp"
#include "../theme.hpp"

namespace openui_fltk {

namespace components {
class Component;
}

struct Surface::Node {
  std::string type;
  std::unique_ptr<components::Component> comp;
  Fl_Widget* w = nullptr;  // owned by its parent group
  Surface* owner = nullptr;
  Node* parent = nullptr;
  std::vector<std::unique_ptr<Node>> kids;
  // Read by the state callbacks of the Surface (onInput, onChoice, onValue).
  std::string binding;                                     // bound state name, empty when not written back
  std::vector<std::pair<std::string, std::string>> items;  // Select: (value, label)
  int pw = 0, h = 0;                                       // assigned width and measured height
};

namespace components {

using openui::Kind;
using openui::Value;
using Node = Surface::Node;

// A form field as the action Session needs it.
struct FieldState {
  std::string name;
  std::string type;     // component type in lower case, as in formState
  std::string binding;  // bound $variable, empty when unbound
  openui::json value;   // what the widget holds, in the shape openui::Session expects
  bool edited = false;  // unbound and not what the program put there: the Session cannot know it
  bool secret = false;  // a password
};

inline const Palette& pal() { return theme().c; }

// What a component may ask the surface while it updates.
class Host {
 public:
  virtual const Value* stateOf(const std::string& name) const = 0;
  virtual bool streaming() const = 0;  // the last refresh was not final
  virtual const openui::Library* library() const = 0;  // nullptr unless Surface::useLibrary was called
  // Creates, reuses or removes the child nodes of `n` inside `group` so they match `kids`, in order.
  virtual void syncKids(Node& n, Fl_Group* group, const std::vector<const Value*>& kids) = 0;

 protected:
  ~Host() = default;
};

class Component {
 public:
  virtual ~Component() = default;
  virtual Fl_Widget* create(Node& n) = 0;  // a widget without parent; callbacks may capture &n
  virtual void update(Node& n, const Value& v, Host& host) = 0;
  virtual int measure(Node& n, int w) = 0;                 // height for width w
  virtual void place(Node&, int /*x*/, int /*y*/) {}       // n.w is already resized
  virtual int naturalWidth(Node&, int /*avail*/) { return -1; }  // content width, -1: fills
  virtual bool hugs() const { return false; }              // takes its natural width by default
  virtual bool stretches() const { return false; }         // framed boxes fill the height of a row
  virtual bool mayBeFlat() const { return false; }         // may legitimately have no height
  virtual bool showsKids() const { return true; }          // false: the children are folded away
  virtual bool field(const Node&, FieldState&) const { return false; }  // true for a form field
  virtual const std::string* formName() const { return nullptr; }       // non-null for a Form
  virtual void setError(Node&, const std::string&) {}                   // FormControl and Form only
  // A component this renderer does not draw reports itself to the host, once.
  virtual const Value* takeHostNotice() { return nullptr; }
  // Visible texts in document order. The default adds nothing of its own and visits the children.
  virtual void texts(const Node& n, std::vector<std::string>& out) const;
};

int measureNode(Node& n, int w);
void placeNode(Node& n, int x, int y);
void collectTexts(const Node& n, std::vector<std::string>& out);  // nothing for a hidden widget

// ───────────────────────────── Registry ─────────────────────────────

class Registry {
 public:
  using Factory = std::unique_ptr<Component> (*)();
  template <class C>
  void add(const std::string& name) {
    factories_[name] = [] { return std::unique_ptr<Component>(new C()); };
  }
  std::unique_ptr<Component> make(const std::string& name) const;  // the unknown frame when not registered
  bool knows(const std::string& name) const { return factories_.count(name) != 0; }

 private:
  std::map<std::string, Factory> factories_;
};
const Registry& registry();

void registerLayout(Registry&);      // Stack, Card, Separator
void registerText(Registry&);        // CardHeader, TextContent, Text, Label, Tag, Metric, Callout
void registerMarkdown(Registry&);    // MarkDownRenderer
void registerButtons(Registry&);     // Button, Buttons
void registerForms(Registry&);       // Form, FormControl, Input, TextArea, Select, SelectItem, Slider
void registerChoices(Registry&);     // CheckBoxGroup, RadioGroup, SwitchGroup and their items
void registerTable(Registry&);       // Table, Col
void registerDisclosure(Registry&);  // Tabs, TabItem, Accordion, AccordionItem
void registerCharts(Registry&);      // BarChart, LineChart, PieChart, Series, Slice
std::unique_ptr<Component> makeUnknown();

// A component that only carries data for its parent (Series, SelectItem...): it draws nothing.
class DataComponent : public Component {
 public:
  Fl_Widget* create(Node& n) override;
  void update(Node&, const Value&, Host&) override {}
  int measure(Node&, int) override { return 0; }
  bool mayBeFlat() const override { return true; }
};

// ───────────────────────────── Values and props ─────────────────────────────

std::string cleanUtf8(const std::string& s);
std::string fmtNum(double d);
std::string show(const Value& v);
const Value* prop(const Value& v, const char* name);
const Value* prop(const Value& v, std::initializer_list<const char*> names);  // the first that is present
std::string propText(const Value& v, const char* name, const std::string& fallback = "");
double propNum(const Value& v, const char* name, double fallback);
bool propBool(const Value& v, const char* name, bool fallback);
// Component items of an array (or single component) prop; anything else is skipped, so a partial tree stays valid.
std::vector<const Value*> comps(const Value& v, const char* name);
// A $binding resolves to the current state value, anything else to itself; nullptr when absent or null.
const Value* resolve(const Value* v, const Host& host);

// ───────────────────────────── Drawing ─────────────────────────────

int textWidth(const std::string& s, Fl_Font f, int size);
int lineHeight(Fl_Font f, int size);
std::string ellipsize(const std::string& s, Fl_Font f, int size, int maxw);
void drawLabel(const std::string& s, int x, int y, int w, int h, Fl_Align align);  // no FLTK symbols
int wrappedHeight(const std::string& s, Fl_Font f, int size, int w);
void drawWrapped(const std::string& s, int x, int y, int w, int h, Fl_Align align = FL_ALIGN_LEFT);
int longestLine(const std::string& s, Fl_Font f, int size);
Fl_Color warningColor();

// ───────────────────────────── Containers and layout ─────────────────────────────

// A container whose children are placed by the layout, not by FLTK's resize rules. A pure move
// (scrolling) still moves the children.
class Panel : public Fl_Group {
 public:
  Panel() : Fl_Group(0, 0, 10, 10) {
    box(FL_NO_BOX);
    end();
  }
  void resize(int X, int Y, int W, int H) override;
};

// A wrapped text in the theme colours.
class TextW : public Fl_Widget {
 public:
  std::string text;
  Fl_Font font = theme().font;
  int size = theme().bodySize;
  bool muted = false;
  TextW() : Fl_Widget(0, 0, 10, 10) { box(FL_NO_BOX); }
  void draw() override;
};

enum class Align { Default, Start, Center, End, Stretch };
enum class Justify { Start, Center, End, Between, Around, Evenly };

struct FlexStyle {
  bool row = false, wrap = false;
  int gap = 8;
  Align align = Align::Default;
  Justify justify = Justify::Start;
};
// direction, gap, align, justify and wrap props; a column unless `row` says otherwise.
FlexStyle flexStyle(const Value& v, bool defaultRow = false);

class Flex {
 public:
  FlexStyle style;
  int measure(std::vector<std::unique_ptr<Node>>& kids, int w);             // content height
  void place(std::vector<std::unique_ptr<Node>>& kids, int x, int y, int h);  // h: height of the box

 private:
  struct Slot {
    Node* node;
    int x, y, line;
  };
  std::vector<Slot> slots_;
  int height_ = 0;
};

}  // namespace components
}  // namespace openui_fltk

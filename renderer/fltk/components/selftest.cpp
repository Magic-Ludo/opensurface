// Selftest of every renderer component with the upstream OpenUI library (libraries/openui-default.library.json),
// plus a few checks with the test library of the fixtures. Needs an X display (Xvfb). See run_selftest.sh.
//   selftest [--shot-dir DIR] [--coverage]
#include <FL/Fl.H>
#include <FL/Fl_Button.H>
#include <FL/Fl_Choice.H>
#include <FL/Fl_Double_Window.H>
#include <FL/Fl_Input.H>
#include <FL/Fl_Image_Surface.H>
#include <FL/Fl_PNG_Image.H>
#include <FL/Fl_RGB_Image.H>
#include <FL/Fl_Slider.H>
#include <FL/fl_draw.H>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <random>
#include <sstream>

#include "bindings.hpp"
#include "component.hpp"
#include "markdown.hpp"
#include "openui_fltk.hpp"
#include "theme.hpp"

namespace fs = std::filesystem;
using openui_fltk::Surface;
using Texts = std::vector<std::string>;

#ifndef SOURCE_DIR
#define SOURCE_DIR "."
#endif

static int checks = 0, failures = 0;
static std::string section;
static void check(bool ok, const std::string& what) {
  ++checks;
  if (!ok) {
    ++failures;
    std::printf("FAIL [%s] %s\n", section.c_str(), what.c_str());
  }
}

static std::string slurp(const fs::path& p) {
  std::ifstream f(p, std::ios::binary);
  if (!f) { std::fprintf(stderr, "cannot read %s\n", p.string().c_str()); std::exit(2); }
  std::ostringstream s;
  s << f.rdbuf();
  return s.str();
}

struct Lib {
  openui::Library lib;
  explicit Lib(const fs::path& p) {
    const auto spec = openui::json::parse(slurp(p));
    lib = openui::Library::fromJson(spec);
    openui_fltk::bindSignatureProps(lib, spec);
  }
};
static const openui::Library& upstream() {
  static Lib l(fs::path(SOURCE_DIR) / "libraries" / "openui-default.library.json");
  return l.lib;
}
static const openui::Library& fixtures() {
  static Lib l(fs::path(SOURCE_DIR) / "fixtures" / "upstream-1.0" / "library.json");
  return l.lib;
}

static void pump() {
  for (int i = 0; i < 3; ++i) Fl::check();
}

struct Doc {
  std::unique_ptr<openui::Stream> stream;
  std::unique_ptr<Fl_Double_Window> win;
  std::unique_ptr<Surface> s;
  std::vector<std::string> unknown, hostEvents;
  openui::Result result;

  Doc(const std::string& program, int w = 640, int h = 480, const openui::Library* lib = nullptr) {
    const openui::Library& l = lib ? *lib : upstream();
    stream = std::make_unique<openui::Stream>(l);
    win = std::make_unique<Fl_Double_Window>(w, h, "selftest");
    win->end();
    s = std::make_unique<Surface>(win.get(), *stream);
    s->useLibrary(l);
    s->hooks().unknownComponent = [this](const std::string& t, const openui::Value&) { unknown.push_back(t); };
    s->hooks().hostEvent = [this](const openui::json& e) { hostEvents.push_back(e.dump()); };
    win->show();
    pump();
    stream->feed(program);
    s->refresh(true);
    result = stream->end();
    pump();
  }
  ~Doc() {
    s.reset();
    win->hide();
    pump();
  }
  Texts texts() const { return s->visibleTexts(); }
  bool has(const std::string& t) const {
    const Texts v = texts();
    return std::find(v.begin(), v.end(), t) != v.end();
  }
  bool hasAll(const Texts& want, std::string* missing = nullptr) const {
    for (const auto& t : want)
      if (!has(t)) {
        if (missing) *missing = t;
        return false;
      }
    return true;
  }
  Fl_Widget* w(const char* type, int i = 0) const { return s->findWidget(type, i); }
};

static std::string join(const Texts& v) {
  std::string o;
  for (const auto& s : v) o += s + "|";
  return o;
}

// The document is valid: no diagnostics, something rendered, no layout problem at two window sizes.
static void sane(Doc& d, const std::string& what) {
  std::string errs;
  for (const auto& e : d.result.errors) errs += e.code + ":" + e.component + e.path + " ";
  check(d.result.errors.empty(), what + ": no diagnostics " + errs);
  check(d.s->contentHeight() > 0, what + ": has a height");
  auto problems = [&](const char* when) {
    const auto p = d.s->layoutProblems();
    check(p.empty(), what + ": layout " + when + (p.empty() ? "" : " (" + p.front() + ")"));
  };
  problems("at full size");
  const int ww = d.win->w(), wh = d.win->h();
  d.win->size(260, 200);
  pump();
  problems("in a 260x200 window");
  d.win->size(ww, wh);
  pump();
}

static void click(Fl_Widget* w) {
  if (!w) return;
  Fl_Window* win = w->window();
  Fl::e_x = w->x() + std::min(w->w() / 2, 8);
  Fl::e_y = w->y() + std::min(w->h() / 2, 10);
  Fl::e_x_root = win->x() + Fl::e_x;
  Fl::e_y_root = win->y() + Fl::e_y;
  Fl::e_state = FL_BUTTON1;
  Fl::e_keysym = FL_Button + 1;
  Fl::e_clicks = 0;
  Fl::e_is_click = 1;
  Fl::handle(FL_PUSH, win);
  Fl::e_state = 0;
  Fl::handle(FL_RELEASE, win);
  pump();
}
static Fl_Widget* child(Fl_Widget* w, int i) {
  Fl_Group* g = w ? w->as_group() : nullptr;
  return g && i < g->children() ? g->child(i) : nullptr;
}

// Renders the window content into an image and counts the pixels close to `c`.
static long countColor(Doc& d, Fl_Color c) {
  uchar r, g, b;
  Fl::get_color(c, r, g, b);
  Fl_Image_Surface surf(d.win->w(), d.win->h());
  Fl_Surface_Device::push_current(&surf);
  surf.draw(d.win.get(), 0, 0);
  Fl_RGB_Image* img = surf.image();
  Fl_Surface_Device::pop_current();
  long n = 0;
  if (img) {
    const uchar* p = reinterpret_cast<const uchar*>(img->data()[0]);
    const int depth = img->d(), line = img->ld() ? img->ld() : img->data_w() * depth;
    for (int y = 0; y < img->data_h(); ++y)
      for (int x = 0; x < img->data_w(); ++x) {
        const uchar* q = p + y * line + x * depth;
        if (std::abs(q[0] - r) <= 6 && std::abs(q[1] - g) <= 6 && std::abs(q[2] - b) <= 6) ++n;
      }
    delete img;
  }
  return n;
}
// The first two categorical series colours of the current theme (the validated reference palette).
static Fl_Color series(int i) {
  static const unsigned dark[] = {0x338CED, 0xE76624, 0x00A888};
  static const unsigned light[] = {0x257DE0, 0xF47230, 0x00B894};
  const unsigned c = openui_fltk::themeMode() == openui_fltk::ThemeMode::Dark ? dark[i] : light[i];
  return fl_rgb_color((c >> 16) & 255, (c >> 8) & 255, c & 255);
}

// ───────────────────────────── Layout ─────────────────────────────

static void testStack() {
  section = "Stack";
  {
    Doc d(R"(root = Stack([Tag("a"), Tag("b"), Tag("c")], "row", "xl"))");
    sane(d, "row");
    Fl_Widget *a = d.w("Tag", 0), *b = d.w("Tag", 1);
    check(a && b && a->y() == b->y() && b->x() - (a->x() + a->w()) == 24, "row with gap xl: 24 px between items");
  }
  {
    Doc d(R"(root = Stack([Tag("a"), Tag("b")], "column", "none"))");
    Fl_Widget *a = d.w("Tag", 0), *b = d.w("Tag", 1);
    check(a && b && b->y() == a->y() + a->h(), "column with gap none: items touch");
  }
  {
    Doc d(R"(root = Stack([Button("Go")], "column", "m", "center"))");
    Fl_Widget *btn = d.w("Button"), *st = d.w("Stack");
    check(btn && st && std::abs((btn->x() - st->x()) - (st->x() + st->w() - btn->x() - btn->w())) <= 1 && btn->w() < st->w(),
          "align center in a column centres a button");
    Doc e(R"(root = Stack([Button("Go")], "column", "m", "end"))");
    btn = e.w("Button");
    st = e.w("Stack");
    check(btn && st && btn->x() + btn->w() == st->x() + st->w(), "align end in a column");
    Doc f(R"(root = Stack([Button("Go")], "column", "m", "stretch"))");
    btn = f.w("Button");
    st = f.w("Stack");
    check(btn && st && btn->w() == st->w(), "align stretch in a column widens a button");
  }
  {
    Doc d(R"(root = Stack([Tag("a"), Tag("b")], "row", "s", "start", "between"))");
    Fl_Widget *b = d.w("Tag", 1), *st = d.w("Stack");
    check(b && st && b->x() + b->w() == st->x() + st->w(), "justify between pushes the last item to the edge");
    Doc e(R"(root = Stack([Tag("a"), Tag("b")], "row", "s", "start", "end"))");
    b = e.w("Tag", 1);
    st = e.w("Stack");
    check(b && st && b->x() + b->w() == st->x() + st->w() && e.w("Tag", 0)->x() > st->x(), "justify end");
  }
  {
    Doc d(R"(root = Stack([c, c, c, c, c, c], "row", "m", "stretch", "start", true)
c = Card([TextContent("cell")]))", 500, 600);
    sane(d, "wrap");
    Fl_Widget *a = d.w("Card", 0), *last = d.w("Card", 5);
    check(a && last && last->y() > a->y() && a->w() >= 190, "wrap: six cards go on several lines");
  }
  {
    Doc d(R"(root = Stack([Tag("a"), Card([TextContent("b")])], "row", "m", "end"))");
    Fl_Widget *t = d.w("Tag"), *c = d.w("Card");
    check(t && c && t->y() + t->h() == c->y() + c->h(), "align end in a row aligns bottoms");
  }
}

static void testCard() {
  section = "Card";
  Doc d(R"(root = Stack([Card([TextContent("in card")]), Card([TextContent("sunk")], "sunk"), Card([TextContent("clear")], "clear"), r])
r = Card([Tag("x"), Tag("y")], "card", "row"))");
  sane(d, "variants");
  check(d.hasAll({"in card", "sunk", "clear"}), "card children are shown");
  Fl_Widget *clear = d.w("Card", 2), *t = d.w("TextContent", 2);
  check(clear && t && t->x() == clear->x(), "variant clear has no padding");
  check(d.w("Tag", 0) && d.w("Tag", 1) && d.w("Tag", 0)->y() == d.w("Tag", 1)->y(), "direction row inside a card");
  Doc f(R"(root = Stack([Card("Old title", [Text("old body")])]))", 400, 300, &fixtures());
  check(f.hasAll({"Old title", "old body"}), "test library: Card title and Text(text)");
}

static void testTextBlocks() {
  section = "text";
  Doc d(R"(root = Stack([CardHeader("Head", "Sub"), TextContent("Plain **bold** words", "large-heavy"), Text("text", "Value line", "+4%", "metric", "lg"), Label("A label")]))");
  sane(d, "CardHeader, TextContent, Text, Label");
  std::string miss;
  check(d.hasAll({"Head", "Sub", "Plain bold words", "Value line", "+4%", "A label"}, &miss), "texts (missing " + miss + ")");
}

static void testTagSeparator() {
  section = "Tag/Separator";
  Doc d(R"(root = Stack([Tag("n"), Tag("i", null, "sm", "info"), Tag("s", null, "lg", "success"), Tag("w", null, "md", "warning"), Tag("d", null, "md", "danger"), Separator(), row])
row = Stack([Tag("l"), Separator("vertical"), Tag("r")], "row"))");
  sane(d, "variants");
  check(d.w("Tag", 1) && d.w("Tag", 2) && d.w("Tag", 1)->h() < d.w("Tag", 2)->h(), "size sm is smaller than lg");
  Fl_Widget *h = d.w("Separator", 0), *v = d.w("Separator", 1);
  check(h && h->w() > 100 && h->h() <= 9, "horizontal separator");
  check(v && v->w() <= 9 && v->h() >= 10, "vertical separator in a row");
}

static void testCallout() {
  section = "Callout";
  Doc d(R"($show = false
root = Stack([Callout("info", "I", "info body"), Callout("warning", "W", "w"), Callout("error", "E", "e"), Callout("success", "S", "s"), Callout("neutral", "N", "n"), Callout("info", "hidden", "h", $show)]))");
  sane(d, "variants");
  check(d.hasAll({"I", "info body", "W", "E", "S", "N"}), "titles and descriptions");
  check(!d.has("hidden"), "visible = false hides the callout");
  d.s->setBoundValue("$unused", 1);
  d.stream->setState("$show", openui::Value::boolean(true));
  d.s->refresh(true);
  pump();
  check(d.has("hidden"), "visible = true shows it again, in place");
}

static void testMarkdown() {
  section = "MarkDownRenderer";
  const char* md = R"md(root = Stack([MarkDownRenderer("# Title\n\nSome **bold**, *italic*, ***both*** and `code`.\n\n## Sub\n\n- one\n- two\n\n1. first\n2. second\n\n<b>not html</b> snake_case_name 2 * 3 * 4", "card")]))md";
  Doc d(md);
  sane(d, "markdown");
  std::string miss;
  check(d.hasAll({"Title", "Some bold, italic, both and code.", "Sub", "one", "two", "first", "second",
                  "<b>not html</b> snake_case_name 2 * 3 * 4"}, &miss),
        "blocks without their markers, HTML left as text (missing " + miss + " in " + join(d.texts()) + ")");
  Doc e(R"x(root = Stack([MarkDownRenderer("**unclosed and [a link](https://example.com)")]))x");
  check(e.has("**unclosed and a link (https://example.com)"), "unmatched markers stay, a link shows its target: " + join(e.texts()));
}

static void testButtons() {
  section = "Button/Buttons";
  Doc d(R"(root = Stack([Buttons([Button("A"), Button("B", Action([@ToAssistant("hi")]), "tertiary"), Button("C", null, "primary", "destructive", "large")]), Buttons([Button("D"), Button("E")], "column")]))");
  sane(d, "buttons");
  check(d.hasAll({"A", "B", "C", "D", "E"}), "labels");
  Fl_Widget *a = d.w("Button", 0), *b = d.w("Button", 1), *c = d.w("Button", 2), *x = d.w("Button", 3), *y = d.w("Button", 4);
  check(a && b && a->y() == b->y() && b->x() > a->x(), "Buttons is a row by default");
  check(x && y && y->y() > x->y() && x->x() == y->x(), "direction column");
  check(c && a && c->h() > a->h(), "size large is taller");
  click(b);
  check(d.hostEvents.size() == 1, "clicking a button runs its action");
}

// ───────────────────────────── Forms ─────────────────────────────

static void testForm() {
  section = "Form";
  Doc d(R"($name = "Ada"
root = Stack([form])
form = Form("f", btns, [f1, f2, f3, f4])
btns = Buttons([Button("Send"), Button("Cancel", null, "secondary")])
f1 = FormControl("Name", Input("name", "your name", "text", {required: true}, $name), "as on your card")
f2 = FormControl("Password", Input("pw", "secret", "password"))
f3 = FormControl("Bio", TextArea("bio", "about you", 4))
f4 = FormControl("Kind", Select("kind", [SelectItem("a", "Alpha"), SelectItem("b", "Beta")], "Pick one")))");
  sane(d, "form");
  std::string miss;
  check(d.hasAll({"Name", "as on your card", "Password", "Bio", "Kind", "Send", "Cancel"}, &miss), "labels, hint and buttons (missing " + miss + ")");
  auto* name = static_cast<Fl_Input*>(d.w("Input", 0));
  auto* pw = static_cast<Fl_Input*>(d.w("Input", 1));
  auto* bio = static_cast<Fl_Input*>(d.w("TextArea"));
  auto* kind = static_cast<Fl_Choice*>(d.w("Select"));
  check(name && std::string(name->value()) == "Ada", "bound value of the upstream Input");
  check(pw && pw->input_type() == FL_SECRET_INPUT, "type password hides the text");
  check(bio && bio->input_type() == FL_MULTILINE_INPUT && bio->h() > name->h() * 2, "TextArea is multiline, 4 rows high");
  check(kind && kind->value() == -1, "Select with a placeholder starts with nothing selected");
  check(d.w("Button", 0) && kind && d.w("Button", 0)->y() > kind->y(), "buttons come after the fields");
  d.s->setBoundString("$name", "Grace");
  check(name && std::string(name->value()) == "Grace", "the state updates the Input in place");
  if (!name) return;
  name->take_focus();
  name->insert("!");
  name->do_callback();
  pump();
  check(std::string(name->value()).find('!') != std::string::npos, "typing still writes through the existing path");
}

static void testSlider() {
  section = "Slider";
  Doc d(R"($vol = [3]
root = Stack([Slider("vol", "continuous", 0, 10, 1, null, "Volume", null, $vol), Slider("b", "discrete", 0, 1, 0.25, [0.5], "Ratio")]))");
  sane(d, "slider");
  auto* a = static_cast<Fl_Slider*>(child(d.w("Slider", 0), 1));
  auto* b = static_cast<Fl_Slider*>(child(d.w("Slider", 1), 1));
  check(a && a->value() == 3 && a->maximum() == 10, "value array of the bound state");
  check(b && b->value() == 0.5 && b->step() == 0.25, "defaultValue and a fractional step");
  check(d.has("Volume") && d.has("Ratio"), "labels");
  Doc f(R"($v = 40
root = Stack([Slider("Level", $v, 0, 100), Text("level")]))", 400, 300, [] {
    static Lib l(fs::path(SOURCE_DIR) / "examples" / "spike.library.json");
    l.lib.setBindable("Slider", "value");
    return &l.lib;
  }());
  auto* c = static_cast<Fl_Slider*>(child(f.w("Slider"), 1));
  check(c && c->value() == 40, "test library Slider(label, value, min, max)");
}

static void testChoices() {
  section = "CheckBoxGroup/RadioGroup/SwitchGroup";
  Doc d(R"($sw = {b: true}
root = Stack([cb, rg, sg])
cb = CheckBoxGroup("cb", [CheckBoxItem("News", "weekly mail", "news", true), CheckBoxItem("Offers", "", "offers")])
rg = RadioGroup("rg", [RadioItem("Free", "0 per month", "free"), RadioItem("Pro", "10 per month", "pro")], "pro")
sg = SwitchGroup("sg", [SwitchItem("Alpha", "first", "a"), SwitchItem("Beta", "second", "b")], "card", $sw))");
  sane(d, "groups");
  std::string miss;
  check(d.hasAll({"News", "weekly mail", "Offers", "Free", "0 per month", "Pro", "Alpha", "Beta"}, &miss), "labels (missing " + miss + ")");
  auto on = [&](const char* t, int i) {
    auto* b = static_cast<Fl_Button*>(d.w(t, i));
    return b && b->value() != 0;
  };
  check(on("CheckBoxItem", 0) && !on("CheckBoxItem", 1), "defaultChecked");
  check(!on("RadioItem", 0) && on("RadioItem", 1), "RadioGroup defaultValue");
  check(!on("SwitchItem", 0) && on("SwitchItem", 1), "SwitchGroup value from the bound state");
  click(d.w("CheckBoxItem", 1));
  check(on("CheckBoxItem", 1) && on("CheckBoxItem", 0), "a checkbox toggles alone");
  click(d.w("RadioItem", 0));
  check(on("RadioItem", 0) && !on("RadioItem", 1), "radios are exclusive");
  click(d.w("SwitchItem", 0));
  check(on("SwitchItem", 0) && on("SwitchItem", 1), "a switch toggles");
  d.s->refresh(true);
  pump();
  check(on("CheckBoxItem", 1) && on("RadioItem", 0) && on("SwitchItem", 0), "a refresh keeps the user's choices");
}

// ───────────────────────────── Form actions and validation ─────────────────────────────

// Loads `program` through the surface, the way a host does when clicks must run on the original text.
static void feedThroughSurface(Doc& d, const std::string& program) {
  d.s->reset();
  d.s->feed(program);
  d.s->refresh(true);
  pump();
}
static void press(Doc& d, int button = 0) {
  if (Fl_Widget* b = d.w("Button", button)) b->do_callback();
  pump();
}
// What the user does: replace the text of a field and let FLTK run its callback.
static void typeInto(Doc& d, const char* type, int index, const std::string& text) {
  auto* in = static_cast<Fl_Input*>(d.w(type, index));
  if (!in) return;
  in->value(text.c_str());
  in->do_callback();
  pump();
}
static void choose(Doc& d, int index, int item) {
  auto* c = static_cast<Fl_Choice*>(d.w("Select", index));
  if (!c) return;
  c->value(item);
  c->do_callback();
  pump();
}
static openui::json lastEvent(const Doc& d) {
  return d.hostEvents.empty() ? openui::json::object() : openui::json::parse(d.hostEvents.back());
}
static std::string sent(const Doc& d, const char* pointer) {
  const openui::json e = lastEvent(d);
  const openui::json::json_pointer p(pointer);
  return e.contains(p) && e.at(p).is_string() ? e.at(p).get<std::string>() : "(absent)";
}
static std::string allEvents(const Doc& d) {
  std::string out;
  for (const auto& e : d.hostEvents) out += e + "\n";
  return out;
}

static void testFormActions() {
  section = "form actions";
  {
    Doc d(R"(root = Stack([a, b])
a = Form("first", Buttons([Button("Send", Action([@ToAssistant("go")]))]), [FormControl("A", Input("x", "", "text", {required: true}))])
b = Form("second", Buttons([Button("Send", Action([@ToAssistant("go")]))]), [FormControl("B", Input("y", "", "text"))]))");
    press(d, 1);
    check(d.hostEvents.size() == 1 && sent(d, "/formName") == "second",
          "of two identical buttons, the clicked one runs in its own form: " + allEvents(d));
    press(d, 0);
    check(d.hostEvents.size() == 1, "and the other one is blocked by its own form");
  }
  {
    Doc d(R"($n = 1
$m = 0
root = Stack([Form("f", Buttons([Button("Bump", Action([@Set($n, $n + 1), @Set($m, $n), @ToAssistant("m=" + $m)]))]), [])]))");
    press(d);
    check(d.s->sessionState().value("$m", -1) == 2 && sent(d, "/humanFriendlyMessage") == "m=2",
          "in a form, each step reads the state left by the previous ones: " + allEvents(d));
  }
  {
    Doc d(R"(root = Stack([Button("Both", @ToAssistant("one"), null, @ToAssistant("two"))]))", 640, 480, &fixtures());
    press(d);
    check(d.hostEvents.size() == 2, "a button's action and its share steps both run");
  }
  {
    Doc d("root = Stack([])");
    feedThroughSurface(d, "```openui\n$mail = \"\"\n$name = \"Ada\"\nroot = Stack([f, r])\n"
                          "f = Form(\"s\", Buttons([Button(\"Send\")]), [FormControl(\"Mail\", "
                          "Input(\"mail\", \"\", \"email\", {required: true, email: true}, $mail))])\n"
                          "r = Stack([Input(\"name\", \"\", \"text\", null, $name), Button(\"Reset\", Action([@Reset($name)]))])\n```\n");
    typeInto(d, "Input", 0, "a@b.co");
    press(d, 0);
    check(d.hostEvents.size() == 1 && sent(d, "/formState/s/mail/value") == "a@b.co",
          "a fenced program keeps what was typed: " + d.s->lastActionError() + allEvents(d));
    auto* name = static_cast<Fl_Input*>(d.w("Input", 1));
    typeInto(d, "Input", 1, "Bob");
    press(d, 1);
    check(name && std::string(name->value()) == "Ada", "@Reset goes back to the declared default, not to the typed text");
  }
  {
    Doc d(R"(root = Stack([Button("Restart", Action([@ToAssistant("again")]))]))");
    d.s->hooks().hostEvent = [&](const openui::json&) { d.s->reset(); };
    press(d);
    check(d.s->visibleTexts().empty(), "a host hook may reset the surface during a click");
  }
}

static void testUnboundFields() {
  section = "unbound fields";
  Doc d(R"(root = Stack([f, page])
f = Form("s", Buttons([Button("Send")]), [a, b, c, e])
a = FormControl("Name", Input("name", "", "text", {required: true}))
b = FormControl("Kind", Select("kind", [SelectItem("a", "Alpha"), SelectItem("b", "Beta")], "Pick", {required: true}))
c = FormControl("Bio", TextArea("bio", "", 2, {required: true}))
e = FormControl("Seeded", Input("seeded", "", "text", null, "seed"))
page = Stack([Input("q", ""), Button("Search")]))");
  press(d);
  check(d.hostEvents.empty(), "empty unbound fields block the form");
  typeInto(d, "Input", 0, "Ada");
  choose(d, 0, 1);
  typeInto(d, "TextArea", 0, "hello");
  typeInto(d, "Input", 1, "changed");
  press(d);
  check(d.hostEvents.size() == 1, "typed values satisfy the rules: " + d.s->lastActionError());
  check(sent(d, "/formState/s/name/value") == "Ada", "Input");
  check(sent(d, "/formState/s/kind/value") == "b", "Select");
  check(sent(d, "/formState/s/bio/value") == "hello", "TextArea");
  check(sent(d, "/formState/s/seeded/value") == "changed", "an edited literal value: " + allEvents(d));
  d.s->refresh(true);
  pump();
  auto* name = static_cast<Fl_Input*>(d.w("Input", 0));
  check(name && std::string(name->value()) == "Ada", "a refresh keeps the typed text");
  typeInto(d, "Input", 2, "cats");
  press(d, 1);
  check(sent(d, "/formState/q/value") == "cats", "a page-level field: " + allEvents(d));
}

static void testSecrets() {
  section = "passwords";
  Doc d(R"($pw = ""
$copy = ""
$step = 0
root = Stack([$step == 0 ? f : g])
f = Form("login", Buttons([Button("Keep", Action([@Set($copy, $pw), @Set($step, 1), @ToAssistant("kept " + $pw)]))]), [p, q])
p = FormControl("Password", Input("pass", "", "password", null, $pw))
q = FormControl("Other", Input("other", "", "password"))
g = Buttons([Button("Tell", Action([@ToAssistant("c=" + $copy)]))]))");
  typeInto(d, "Input", 0, "Zq9");
  typeInto(d, "Input", 1, "unbound-secret");
  press(d);
  press(d);
  const std::string all = allEvents(d);
  check(d.hostEvents.size() == 2, "both clicks sent an event: " + all);
  check(all.find("Zq9") == std::string::npos, "no password in any event, even copied and on a later click: " + all);
  check(all.find("unbound-secret") == std::string::npos, "nor the text of an unbound password field");
  const std::vector<std::string> names = d.s->secretStates();
  check(names == std::vector<std::string>({"$copy", "$pw"}),
        "the host can ask which variables are secret, after their field is gone: " + join(names));
}

// A password bound to a $variable that was never declared is in the state now: it must stay secret.
static void testSecretNullBinding() {
  section = "passwords bound to a null state";
  Doc d(R"(root = Stack([Form("login", Buttons([Button("Go", Action([@ToAssistant("p=" + $pw)]))]), [Input("pass", "", "password", null, $pw)])]))");
  typeInto(d, "Input", 0, "Kx7secret");
  press(d);
  check(d.hostEvents.size() == 1 && allEvents(d).find("Kx7secret") == std::string::npos,
        "the password is in no event: " + allEvents(d));
  check(d.s->secretStates() == std::vector<std::string>{"$pw"}, "the variable is listed as secret: " + join(d.s->secretStates()));
}

// The message under a field or a form, in both themes, until the next input.
static void testValidationMessages() {
  section = "validation messages";
  const std::string required = "This field is required";
  for (auto mode : {openui_fltk::ThemeMode::Dark, openui_fltk::ThemeMode::Light}) {
    openui_fltk::setThemeMode(mode);
    const std::string m = mode == openui_fltk::ThemeMode::Dark ? " (dark)" : " (light)";
    Doc d(R"(root = Stack([f, after])
f = Form("s", Buttons([Button("Send")]), [a, b])
a = FormControl("Name", Input("name", "", "text", {required: true}), "a hint")
b = FormControl("Code", Input("code", "", "text", {minLength: 3}))
after = TextContent("after the form"))");
    const Fl_Color red = openui_fltk::theme().c.error;
    const int height = d.s->contentHeight();
    check(countColor(d, red) == 0 && !d.has(required), "no message before a submission" + m);
    typeInto(d, "Input", 1, "ab");
    press(d);
    std::string miss;
    check(d.hasAll({required, "Use at least 3 characters"}, &miss), "each failing field says why (missing " + miss + ")" + m);
    const Texts v = d.texts();
    const auto at = [&](const std::string& t) { return std::find(v.begin(), v.end(), t) - v.begin(); };
    check(at("Name") < at(required) && at(required) < at("Code"), "the message sits under its own field" + m);
    check(countColor(d, red) > 20, "it is drawn in the error colour" + m);
    check(d.s->contentHeight() > height, "the layout makes room for it" + m);
    check(d.s->layoutProblems().empty(), "layout stays valid" + m);
    d.s->refresh(true);
    pump();
    check(d.has(required), "a refresh keeps the message" + m);
    typeInto(d, "Input", 0, "A");
    check(!d.has(required) && d.has("Use at least 3 characters"), "typing in a field clears its message only" + m);
    typeInto(d, "Input", 1, "abc");
    check(!d.has("Use at least 3 characters") && countColor(d, red) == 0 && d.s->contentHeight() == height,
          "no message and no extra space left" + m);
  }
  openui_fltk::setThemeMode(openui_fltk::ThemeMode::Dark);
  {
    // Fields placed in a form without a FormControl: the messages go under the form.
    Doc d(R"(root = Stack([Form("s", [a, b, Button("Send", Action([@ToAssistant("go")]))]), Text("after")])
a = Input("nick", "", "", {required: true})
b = Select("kind", [SelectItem("x", "X")], "", {required: true}))", 640, 480, &fixtures());
    press(d);
    check(d.hostEvents.size() <= 1, "submitted or blocked");
    const bool nick = d.has("nick: " + required);
    check(nick, "the message is under the form, with the field name: " + join(d.texts()));
    check(d.s->layoutProblems().empty(), "layout stays valid");
    typeInto(d, "Input", 0, "Zed");
    check(!d.has("nick: " + required), "typing clears it");
    press(d);
    check(!d.has("nick: " + required), "a field that passes has no message");
  }
  {
    Doc d(R"(root = Stack([Form("s", Buttons([Button("Send")]), [FormControl("K", Select("k", [SelectItem("a", "A")], "Pick", {required: true}))])]))");
    press(d);
    check(d.has(required), "a Select says why too");
    choose(d, 0, 0);
    check(!d.has(required), "choosing clears it");
    d.s->reset();
    pump();
    check(d.s->visibleTexts().empty(), "reset clears the messages with the document");
  }
}

// ───────────────────────────── Choice groups and Slider as form fields ─────────────────────────────

// Core only (openui::Session, no widget): a form of the four components, unbound and bound.
static const char* kFieldsUnbound = R"oui(root = Stack([f])
f = Form("s", Buttons([send]), [a, b, c, d, e, g])
send = Button("Send", Action([@ToAssistant("go")]))
a = FormControl("Topics", CheckBoxGroup("topics", [CheckBoxItem("UI", "", "ui", true), CheckBoxItem("Tools", "", "tools")]))
b = FormControl("Meal", RadioGroup("meal", [RadioItem("All", "", "all"), RadioItem("Veg", "", "veg")], "veg"))
c = FormControl("Notify", SwitchGroup("notify", [SwitchItem("Changes", "", "changes", true), SwitchItem("News", "", "news")]))
d = FormControl("Days", Slider("days", "discrete", 1, 3, 1, [2]))
e = FormControl("Level", Slider("level", "continuous", 4, 10, 1))
g = FormControl("Plan", RadioGroup("plan", [RadioItem("Pro", "", "pro")]))
)oui";

static const char* kFieldsBound = R"oui($ui = {tools: true}
$meal = "all"
$days = [3]
$none = null
root = Stack([f])
f = Form("s", Buttons([send, reset]), [a, b, c, d])
send = Button("Send", Action([@ToAssistant("go")]))
reset = Button("Reset", Action([@Reset($ui, $meal, $days)]))
a = CheckBoxGroup("topics", [CheckBoxItem("UI", "", "ui", true), CheckBoxItem("Tools", "", "tools")], null, $ui)
b = RadioGroup("meal", [RadioItem("All", "", "all"), RadioItem("Veg", "", "veg")], "veg", null, $meal)
c = SwitchGroup("notify", [SwitchItem("Changes", "", "changes", true)], "card", $none)
d = Slider("days", "discrete", 1, 3, 1, [2], "Days", null, $days)
)oui";

static openui::ToolFn noTools() {
  return [](const std::string&, const openui::json&, openui::json&) { return false; };
}
// formState.s.<name>.value of the last event, as JSON text.
static std::string formValue(const openui::Session& s, const std::string& name) {
  if (s.events().empty()) return "(no event)";
  const openui::json& form = s.events().back().formState;
  if (!form.contains("s") || !form["s"].contains(name)) return "(absent)";
  return form["s"][name]["value"].dump();
}
static std::string blockedBy(const openui::Session& s) {
  std::string out;
  if (!s.errors().empty())
    for (const auto& f : s.errors().back().fields) out += f.name + ":" + f.rule + " ";
  return out;
}

static void testSessionFields() {
  section = "Session: choice and slider fields";
  auto expect = [](const openui::Session& s, const std::string& name, const std::string& want, const std::string& what) {
    const std::string got = formValue(s, name);
    check(got == want, what + ": " + name + " = " + got + ", expected " + want);
  };
  {
    openui::Session s(upstream(), noTools());
    s.load(kFieldsUnbound);
    s.click("send");
    expect(s, "topics", R"({"ui":true,"tools":false})", "initial value from defaultChecked");
    expect(s, "meal", R"("veg")", "initial value from defaultValue");
    expect(s, "notify", R"({"changes":true,"news":false})", "initial value from defaultChecked");
    expect(s, "days", "[2]", "initial value from defaultValue");
    expect(s, "level", "[4]", "a slider without a default starts at its minimum");
    expect(s, "plan", R"("")", "a radio group without a default is empty");
    check(!s.events().empty() && s.events().back().formState["s"].value("/days/componentType"_json_pointer, "") == "slider",
          "componentType is the component name in lower case");
    s.setField("s", "topics", {{"ui", false}, {"tools", true}}, "checkboxgroup");
    s.setField("s", "days", openui::json::array({3}), "slider");
    s.click("send");
    expect(s, "topics", R"({"ui":false,"tools":true})", "what the user picked");
    expect(s, "days", "[3]", "what the user picked");
  }
  {
    openui::Session s(upstream(), noTools());
    s.load(kFieldsBound);
    s.click("send");
    expect(s, "topics", R"({"ui":true,"tools":true})", "bound record over the defaults");
    expect(s, "meal", R"("all")", "bound state wins over defaultValue");
    expect(s, "notify", R"({"changes":true})", "a null state shows the defaults");
    expect(s, "days", "[3]", "bound slider");
    openui::Value days = openui::Value::array();
    days.arr->push_back(openui::Value::number(1));
    s.setState({{"$days", days}, {"$meal", openui::Value::str("veg")}});
    s.click("send");
    expect(s, "days", "[1]", "a state change reaches the field");
    expect(s, "meal", R"("veg")", "a state change reaches the field");
    s.click("reset");
    s.click("send");
    expect(s, "days", "[3]", "@Reset restores the declared default");
    expect(s, "meal", R"("all")", "@Reset restores the declared default");
  }
  {
    // Rules (section 5.4) block the submission.
    openui::Session s(upstream(), noTools());
    s.load(R"oui(root = Stack([f])
f = Form("s", Buttons([send]), [a, b, d, e])
send = Button("Send", Action([@ToAssistant("go")]))
a = CheckBoxGroup("topics", [CheckBoxItem("UI", "", "ui"), CheckBoxItem("Tools", "", "tools")], {required: true})
b = RadioGroup("meal", [RadioItem("All", "", "all")], null, {required: true})
d = Slider("days", "discrete", 1, 10, 1, [2], "Days", {min: 3, max: 5})
e = Slider("range", "continuous", 0, 10, 1, [4, 9], "Range", {required: true, max: 8, minLength: 3})
)oui");
    s.click("send");
    check(s.events().empty() && blockedBy(s) == "topics:required meal:required days:min range:max ",
          "each failing rule blocks the form: " + blockedBy(s));
    s.setField("s", "topics", {{"ui", true}, {"tools", false}}, "checkboxgroup");
    s.setField("s", "meal", "all", "radiogroup");
    s.setField("s", "days", openui::json::array({6}), "slider");
    s.setField("s", "range", openui::json::array({4, 8}), "slider");
    s.click("send");
    check(s.events().empty() && blockedBy(s) == "days:max ", "only the field still failing: " + blockedBy(s));
    s.setField("s", "days", openui::json::array({4}), "slider");
    s.click("send");
    check(s.events().size() == 1, "valid values go out: " + blockedBy(s));
  }
}

// A $variable that is null or was never declared still binds (section 5.2), and Session writes it.
static void testSessionNullBindings() {
  section = "Session: bindings to a null state";
  openui::Session s(upstream(), noTools());
  s.load(R"oui($text = null
root = Stack([t, m, d, c])
t = Input("t", "", "text", null, $text)
m = RadioGroup("m", [RadioItem("All", "", "all")], null, null, $meal)
d = Slider("d", "discrete", 1, 3, 1, [2], "Days", null, $days)
c = CheckBoxGroup("c", [CheckBoxItem("UI", "", "ui")], null, $ui)
)oui");
  check(s.type("t", "hi") && s.state().value("$text", openui::json()) == "hi", "Input: " + s.state().dump());
  check(s.enter("m", "all") && s.state().value("$meal", openui::json()) == "all", "RadioGroup: " + s.state().dump());
  check(s.enter("d", openui::json::array({3})) && s.state().value("$days", openui::json()) == openui::json::array({3}),
        "Slider: " + s.state().dump());
  check(s.enter("c", {{"ui", true}}) && s.state().value("$ui", openui::json()) == openui::json({{"ui", true}}),
        "CheckBoxGroup: " + s.state().dump());
  check(!s.enter("nope", 1), "no such field");
}

static openui::json stateOf(Doc& d, const std::string& name) {
  for (const auto& kv : d.stream->end().state)
    if (kv.first == name) return openui::toJson(kv.second);
  return "(undeclared)";
}
static Fl_Slider* sliderOf(Doc& d, int index = 0) { return static_cast<Fl_Slider*>(child(d.w("Slider", index), 1)); }
static void moveSlider(Doc& d, int index, double v) {
  Fl_Slider* s = sliderOf(d, index);
  if (!s) return;
  s->value(v);
  s->do_callback();
  pump();
}
static bool isOn(Doc& d, const char* type, int i) {
  auto* b = static_cast<Fl_Button*>(d.w(type, i));
  return b && b->value() != 0;
}
// formState.s.<name>.value of the last host event of the surface.
static std::string sentValue(const Doc& d, const std::string& name) {
  const openui::json e = lastEvent(d);
  const openui::json::json_pointer p("/formState/s/" + name + "/value");
  return e.contains(p) ? e.at(p).dump() : "(absent)";
}

static void testBoundFields() {
  section = "bound choice and slider fields";
  Doc d(R"($ui = {tools: true}
$meal = "all"
$sw = null
$days = [3]
$range = [2, 8]
root = Stack([a, b, c, e, g, TextContent("meal=" + $meal + " days=" + $days), Button("Reset", Action([@Reset($ui, $meal, $days)]))])
a = CheckBoxGroup("topics", [CheckBoxItem("UI", "", "ui", true), CheckBoxItem("Tools", "", "tools")], null, $ui)
b = RadioGroup("meal", [RadioItem("All", "", "all"), RadioItem("Veg", "", "veg")], "veg", null, $meal)
c = SwitchGroup("notify", [SwitchItem("Changes", "", "changes", true), SwitchItem("News", "", "news")], "card", $sw)
e = Slider("days", "discrete", 1, 3, 1, [2], "Days", null, $days)
g = Slider("range", "continuous", 0, 10, 1, null, "Range", null, $range))");
  sane(d, "bound");
  check(isOn(d, "CheckBoxItem", 0) && isOn(d, "CheckBoxItem", 1) && isOn(d, "RadioItem", 0) && isOn(d, "SwitchItem", 0),
        "widgets show the state over the defaults");
  check(stateOf(d, "$sw").is_null(), "showing a default does not write it");
  click(d.w("CheckBoxItem", 0));
  check(stateOf(d, "$ui").dump() == R"({"ui":false,"tools":true})", "a checkbox writes the whole record: " + stateOf(d, "$ui").dump());
  click(d.w("RadioItem", 1));
  check(stateOf(d, "$meal") == "veg", "a radio writes its value: " + stateOf(d, "$meal").dump());
  click(d.w("SwitchItem", 1));
  check(stateOf(d, "$sw").dump() == R"({"changes":true,"news":true})", "a switch writes the whole record: " + stateOf(d, "$sw").dump());
  moveSlider(d, 0, 1);
  check(stateOf(d, "$days").dump() == "[1]", "a slider writes its array: " + stateOf(d, "$days").dump());
  check(d.has("meal=veg days=1"), "what depends on the state follows: " + join(d.texts()));
  moveSlider(d, 1, 5);
  check(stateOf(d, "$range").dump() == "[5,8]", "the knob moves the first value, the others are kept: " + stateOf(d, "$range").dump());
  click(d.w("Slider", 0) ? static_cast<Fl_Widget*>(sliderOf(d, 0)) : nullptr);  // a real press at the low end
  check(stateOf(d, "$days").dump() == "[1]", "pointer input writes too: " + stateOf(d, "$days").dump());
  openui::Value record = openui::Value::object();
  record.set("ui", openui::Value::boolean(true));
  record.set("tools", openui::Value::boolean(false));
  d.stream->setState("$ui", record);
  d.s->setBoundString("$meal", "all");
  check(isOn(d, "CheckBoxItem", 0) && !isOn(d, "CheckBoxItem", 1) && isOn(d, "RadioItem", 0) && !isOn(d, "RadioItem", 1),
        "a state change reaches the widgets");
  click(d.w("RadioItem", 1));
  moveSlider(d, 0, 2);
  press(d);
  check(isOn(d, "RadioItem", 0) && sliderOf(d, 0) && sliderOf(d, 0)->value() == 3 && isOn(d, "CheckBoxItem", 1),
        "@Reset puts the widgets back to the declared defaults");
}

static void testChoiceFormActions() {
  section = "choice and slider fields in forms";
  {
    Doc d(kFieldsUnbound);
    press(d);
    check(sentValue(d, "topics") == R"({"ui":true,"tools":false})" && sentValue(d, "meal") == R"("veg")" &&
              sentValue(d, "days") == "[2]" && sentValue(d, "level") == "[4]",
          "defaults are sent: " + allEvents(d));
    click(d.w("CheckBoxItem", 1));
    click(d.w("RadioItem", 0));
    click(d.w("SwitchItem", 0));
    moveSlider(d, 0, 3);
    press(d);
    check(sentValue(d, "topics") == R"({"ui":true,"tools":true})", "CheckBoxGroup: " + sentValue(d, "topics"));
    check(sentValue(d, "meal") == R"("all")", "RadioGroup: " + sentValue(d, "meal"));
    check(sentValue(d, "notify") == R"({"changes":false,"news":false})", "SwitchGroup: " + sentValue(d, "notify"));
    check(sentValue(d, "days") == "[3]", "Slider: " + sentValue(d, "days"));
    d.s->refresh(true);
    pump();
    check(isOn(d, "CheckBoxItem", 1) && sliderOf(d) && sliderOf(d)->value() == 3, "a refresh keeps unbound picks");
  }
  {
    // Blocked submission, message under the field, gone as soon as the user acts on it.
    const std::string required = "This field is required";
    Doc d(R"(root = Stack([Form("s", Buttons([Button("Send")]), [a, b, c])])
a = FormControl("Topics", CheckBoxGroup("topics", [CheckBoxItem("UI", "", "ui")], {required: true}))
b = FormControl("Meal", RadioGroup("meal", [RadioItem("All", "", "all")], null, {required: true}))
c = FormControl("Days", Slider("days", "discrete", 1, 5, 1, [1], "Days", {min: 2})))");
    press(d);
    check(d.hostEvents.empty(), "failing rules block the form: " + allEvents(d));
    const Texts v = d.texts();
    check(std::count(v.begin(), v.end(), required) == 2 && d.has("Enter a value of at least 2"),
          "each field says why: " + join(v));
    check(d.s->layoutProblems().empty(), "layout stays valid");
    click(d.w("CheckBoxItem"));
    const Texts after = d.texts();
    check(std::count(after.begin(), after.end(), required) == 1, "checking a box clears its own message only: " + join(after));
    click(d.w("RadioItem"));
    check(!d.has(required), "picking clears the message");
    moveSlider(d, 0, 4);
    check(!d.has("Enter a value of at least 2"), "moving the slider clears it");
    press(d);
    check(d.hostEvents.size() == 1, "then the form goes out: " + d.s->lastActionError());
  }
  {
    // Without a FormControl the message goes under the form, with the field name.
    Doc d(R"(root = Stack([Form("s", Buttons([Button("Send")]), [c])])
c = CheckBoxGroup("topics", [CheckBoxItem("UI", "", "ui")], {required: true}))");
    press(d);
    check(d.has("topics: This field is required"), "message under the form: " + join(d.texts()));
  }
}

// ───────────────────────────── Table, Tabs, Accordion ─────────────────────────────

static void testTable() {
  section = "Table";
  Doc d(R"(root = Stack([t])
rows = [{n: "nginx", s: "up", d: 42}, {n: "redis", s: "down", d: 3}]
t = Table([Col("Name", rows.n), Col("Status", @Each(rows, "r", Tag(r.s, null, "sm", r.s == "up" ? "success" : "danger"))), Col("Days", rows.d, "number"), Col("Act", @Each(rows, "r", Button("Open " + r.n, Action([@ToAssistant("open " + r.n)]))), "action")]))");
  sane(d, "cells");
  std::string miss;
  check(d.hasAll({"Name", "Status", "Days", "nginx", "up", "redis", "down", "42", "Open redis"}, &miss), "texts (missing " + miss + ": " + join(d.texts()) + ")");
  check(d.w("Tag", 1) && d.w("Button", 1), "components are real widgets in cells");
  click(d.w("Button", 1));
  check(d.hostEvents.size() == 1 && d.hostEvents[0].find("open redis") != std::string::npos, "a button in a cell runs its row's action");
  // Pagination: 10 rows per page, like upstream.
  std::string nums;
  for (int i = 1; i <= 23; ++i) nums += (i > 1 ? "," : "") + std::to_string(i * 111);
  Doc p("root = Stack([Table([Col(\"N\", [" + nums + "], \"number\")])])", 500, 600);
  check(p.has("1110") && !p.has("1221") && p.has("1 / 3"), "first page holds rows 1 to 10");
  Fl_Widget* pager = child(p.w("Table"), 1);
  click(child(pager, 1));
  check(p.has("1221") && !p.has("1110") && p.has("2 / 3"), "next page");
  click(child(pager, 0));
  check(p.has("1110") && p.has("1 / 3"), "previous page");
}

static void testTabs() {
  section = "Tabs";
  Doc d(R"(root = Stack([Tabs([a, b])])
a = TabItem("a", "First", [TextContent("alpha content")])
b = TabItem("b", "Second", [TextContent("beta content"), Tag("beta tag")]))");
  sane(d, "tabs");
  check(d.hasAll({"First", "Second", "alpha content"}) && !d.has("beta content"), "the first tab is shown: " + join(d.texts()));
  Fl_Widget* head = child(d.w("Tabs"), 0);
  click(child(head, 1));
  check(d.has("beta content") && d.has("beta tag") && !d.has("alpha content"), "clicking the second header shows it");
  check(d.s->layoutProblems().empty(), "layout stays valid after switching");
  d.s->refresh(true);
  pump();
  check(d.has("beta content"), "a refresh keeps the selected tab");
}

static void testAccordion() {
  section = "Accordion";
  Doc d(R"(root = Stack([Accordion([a, b])])
a = AccordionItem("a", "Question one", [TextContent("answer one")])
b = AccordionItem("b", "Question two", [TextContent("answer two")]))");
  sane(d, "accordion");
  check(d.hasAll({"Question one", "Question two", "answer one"}) && !d.has("answer two"), "the first section is open");
  click(child(d.w("AccordionItem", 1), 0));
  check(d.has("answer two") && !d.has("answer one"), "opening one closes the other");
  click(child(d.w("AccordionItem", 1), 0));
  check(!d.has("answer two") && !d.has("answer one"), "a section can be closed");
  check(d.s->layoutProblems().empty(), "layout stays valid");
}

// ───────────────────────────── Charts ─────────────────────────────

static void testCharts() {
  section = "charts";
  const char* bar = R"(root = Stack([BarChart(["Jan", "Feb", "Mar"], [Series("Views", [10, 30, 20]), Series("Sales", [5, -2, null])], "grouped", "Month", "Count", 220)]))";
  for (auto mode : {openui_fltk::ThemeMode::Dark, openui_fltk::ThemeMode::Light}) {
    openui_fltk::setThemeMode(mode);
    const std::string m = mode == openui_fltk::ThemeMode::Dark ? " (dark)" : " (light)";
    Doc d(bar);
    sane(d, "BarChart" + m);
    std::string miss;
    check(d.hasAll({"Jan", "Feb", "Mar", "Views", "Sales", "Month", "Count"}, &miss), "labels and legend (missing " + miss + ")" + m);
    check(countColor(d, series(0)) > 500 && countColor(d, series(1)) > 50, "both series are painted" + m);
    Fl_Widget* c = d.w("BarChart");
    check(c && c->h() >= 220, "height prop");
    Doc l(R"(root = Stack([LineChart(["a", "b", "c", "d"], [Series("one", [1, 4, 2, 8]), Series("two", [3, null, 5, 1])], "natural")]))");
    sane(l, "LineChart" + m);
    check(countColor(l, series(0)) > 100 && countColor(l, series(1)) > 50, "both lines are painted" + m);
    Doc p(R"(root = Stack([PieChart(["x", "y", "z"], [50, 30, 20], "donut")]))");
    sane(p, "PieChart" + m);
    check(p.hasAll({"x", "y", "z"}), "slice labels" + m);
    check(countColor(p, series(0)) > 1000 && countColor(p, series(1)) > 500 && countColor(p, series(2)) > 300, "three slices are painted" + m);
  }
  openui_fltk::setThemeMode(openui_fltk::ThemeMode::Dark);
  Doc s(R"(root = Stack([BarChart(["a", "b"], [Series("u", [1, 2]), Series("v", [3, 4])], "stacked"), LineChart(["a", "b"], [Series("u", [1, 2])], "step"), PieChart(["a", "b"], [1, 1], "pie", "semiCircular")]))", 640, 900);
  sane(s, "stacked, step, semi-circular");
  // Hover: a readout names the value under the pointer.
  Doc h(R"(root = Stack([BarChart(["Jan"], [Series("Views", [10])])]))");
  Fl_Widget* c = h.w("BarChart");
  std::string tip;
  if (!c) { check(false, "there is a BarChart widget"); return; }
  for (int y = c->y(); y < c->y() + c->h() && tip.empty(); y += 4)
    for (int x = c->x(); x < c->x() + c->w() && tip.empty(); x += 4) {
      Fl::e_x = x;
      Fl::e_y = y;
      c->handle(FL_MOVE);
      tip = c->label() ? c->label() : "";
    }
  check(tip.find("10") != std::string::npos && tip.find("Views") != std::string::npos, "hover readout: " + tip);
  // Hostile data must not crash or hang.
  std::string many, labels;
  for (int i = 0; i < 3000; ++i) {
    many += (i ? "," : "") + std::to_string(i % 7);
    labels += (i ? ",\"l" : "\"l") + std::to_string(i) + "\"";
  }
  Doc big("root = Stack([BarChart([" + labels + "], [Series(\"s\", [" + many + "])]), PieChart([" + labels + "], [" + many +
          "]), LineChart([" + labels + "], [Series(\"s\", [" + many + "])])])");
  check(big.s->layoutProblems().empty(), "3000 points");
  Doc odd(R"(root = Stack([BarChart([], []), PieChart(["a"], [0]), PieChart(["a","b"], [-1, -2]), LineChart(["a"], [Series("s", [1e308 * 10])], "linear", "", "", 1e9), BarChart(["a"], [Series("s", [-1e308])])]))");
  check(odd.s->layoutProblems().empty(), "empty, negative and infinite data");
  countColor(odd, series(0));  // and draws them
}

// ───────────────────────────── TextCallout, TagBlock, EntityList ─────────────────────────────

static void testTextCallout() {
  section = "TextCallout";
  Doc d(R"(root = Stack([TextCallout("success", "Saved", "All good"), TextCallout("danger", "Failed", "Try again"), TextCallout(null, "Plain", "No variant")]))");
  sane(d, "TextCallout");
  check(d.unknown.empty(), "TextCallout is drawn, not unknown: " + join(d.unknown));
  std::string miss;
  check(d.hasAll({"Saved", "All good", "Failed", "Try again", "Plain", "No variant"}, &miss), "title and description (missing " + miss + ")");
}

static void testTagBlock() {
  section = "TagBlock";
  Doc d(R"(root = Stack([TagBlock(["alpha", "beta", "gamma"]), TagBlock(["one"], "sm"), TagBlock(["two"], "lg")]))");
  sane(d, "TagBlock");
  check(d.unknown.empty(), "TagBlock is drawn");
  std::string miss;
  check(d.hasAll({"alpha", "beta", "gamma", "one", "two"}, &miss), "every tag text (missing " + miss + ")");
  Fl_Widget *a = d.w("TagBlock", 0), *b = d.w("TagBlock", 1);
  check(a && b && b->y() > a->y(), "blocks stack");
  Doc empty(R"(root = Stack([TagBlock([]), TextContent("after")]))");
  check(empty.has("after") && empty.s->layoutProblems().empty(), "an empty TagBlock does not break layout");
}

static void testEntityList() {
  section = "EntityList";
  Doc d(R"(root = Stack([EntityList([{left: "Name", right: "Ada"}, {left: "Score", right: "42", rightVariant: "number"}], "default", {left: "Field", right: "Value"}, {left: "Total", right: "42", rightVariant: "number"})]))");
  sane(d, "EntityList");
  check(d.unknown.empty(), "EntityList is drawn");
  std::string miss;
  check(d.hasAll({"Name", "Ada", "Score", "42", "Field", "Value", "Total"}, &miss), "header, rows and footer (missing " + miss + ")");
  Doc small(R"(root = Stack([EntityList([{left: "K", right: "V"}], "small")]))");
  check(small.hasAll({"K", "V"}), "small size rows");
  Doc plain(R"(root = Stack([EntityList([{left: "K", right: "V"}])]))");
  check(plain.hasAll({"K", "V"}), "rows without header or footer");
}

// ───────────────────────────── Steps, ListBlock, Carousel ─────────────────────────────

static void testSteps() {
  section = "Steps";
  Doc d(R"(root = Stack([Steps([StepsItem("Create account", "Pick a name"), StepsItem("Verify email", "Open the link"), StepsItem("Start", "You are in")])]))");
  sane(d, "Steps");
  check(d.unknown.empty(), "Steps and StepsItem are drawn");
  std::string miss;
  check(d.hasAll({"Create account", "Pick a name", "Verify email", "Open the link", "Start", "You are in"}, &miss),
        "titles and details (missing " + miss + ")");
  Fl_Widget *a = d.w("StepsItem", 0), *b = d.w("StepsItem", 1);
  check(a && b && b->y() > a->y(), "steps stack vertically");
}

static void testListBlock() {
  section = "ListBlock";
  Doc d(R"(root = Stack([ListBlock([ListItem("First", "the first"), ListItem("Second", "the second")], "number"), ListBlock([ListItem("Pic", "with image", {src: "x.png", alt: "a pic"})], "image", "small")]))");
  sane(d, "ListBlock");
  check(d.unknown.empty(), "ListBlock and ListItem are drawn");
  std::string miss;
  check(d.hasAll({"First", "the first", "Second", "the second", "Pic", "with image"}, &miss), "titles and subtitles (missing " + miss + ")");
  Doc act(R"(root = Stack([ListBlock([ListItem("Open", "tap it", null, "Open", Action([@ToAssistant("opened")]))])]))");
  check(act.w("ListItem", 0) != nullptr, "an actionable item is a widget");
  click(act.w("ListItem", 0));
  check(act.hostEvents.size() == 1 && act.hostEvents[0].find("opened") != std::string::npos,
        "clicking an actionable item runs its action: " + join(act.hostEvents));
}

static void testCarousel() {
  section = "Carousel";
  Doc d(R"(root = Stack([Carousel([[TextContent("slide one")], [TextContent("slide two"), Tag("t")]])]))");
  sane(d, "Carousel");
  check(d.unknown.empty(), "Carousel is drawn, not unknown");
  check(d.has("slide one") && !d.has("slide two"), "only the first slide shows: " + join(d.texts()));
  Fl_Widget* next = child(child(d.w("Carousel"), 0), 1);
  click(next);
  check(d.has("slide two") && d.has("t") && !d.has("slide one"), "next shows the second slide: " + join(d.texts()));
  check(d.s->layoutProblems().empty(), "layout stays valid after paging");
  d.s->refresh(true);
  pump();
  check(d.has("slide two"), "a refresh keeps the current slide");
}

// ───────────────────────────── Chips and OptionCards ─────────────────────────────

static void testChips() {
  section = "Chips";
  Doc d(R"(root = Stack([Form("s", Buttons([Button("Send")]), [FormControl("Topics", Chips("topics", "multiple", [ChipItem("ui", "UI"), ChipItem("tools", "Tools"), ChipItem("off", "Off", null, true)], null, ["ui"])), FormControl("Meal", Chips("meal", "single", [ChipItem("all", "All"), ChipItem("veg", "Veg")], null, "veg"))])]))");
  sane(d, "Chips");
  check(d.unknown.empty(), "Chips and ChipItem are drawn");
  check(d.hasAll({"UI", "Tools", "Off", "All", "Veg"}), "chip labels: " + join(d.texts()));
  auto on = [&](int i) { auto* b = static_cast<Fl_Button*>(d.w("ChipItem", i)); return b && b->value() != 0; };
  check(on(0) && !on(1) && !on(3) && on(4), "defaultValue seeds single and multiple");
  click(d.w("ChipItem", 1));
  check(on(0) && on(1), "multiple chips toggle independently");
  click(d.w("ChipItem", 3));
  check(on(3) && !on(4), "a single chip is exclusive");
  click(d.w("ChipItem", 2));
  check(!on(2), "a disabled chip cannot be picked");
  press(d);
  check(sentValue(d, "topics") == R"(["ui","tools"])" && sentValue(d, "meal") == R"("all")",
        "form sends values in item order: topics=" + sentValue(d, "topics") + " meal=" + sentValue(d, "meal") + " " + allEvents(d));
  d.s->refresh(true);
  pump();
  check(on(1) && on(3), "a refresh keeps the picks");
}

static void testOptionCards() {
  section = "OptionCards";
  Doc d(R"(root = Stack([Form("s", Buttons([Button("Send")]), [FormControl("Plan", OptionCards("plan", "single", [OptionCard("free", "Free", "0 per month"), OptionCard("pro", "Pro", "10 per month"), OptionCard("locked", "Locked", null, null, true)], null, "pro")), FormControl("Addons", OptionCards("addons", "multiple", [OptionCard("a", "Addon A"), OptionCard("b", "Addon B")], null, ["a"]))])]))");
  sane(d, "OptionCards");
  check(d.unknown.empty(), "OptionCards and OptionCard are drawn");
  check(d.hasAll({"Free", "0 per month", "Pro", "10 per month", "Locked", "Addon A", "Addon B"}), "titles and subtitles: " + join(d.texts()));
  auto on = [&](int i) { auto* b = static_cast<Fl_Button*>(d.w("OptionCard", i)); return b && b->value() != 0; };
  check(!on(0) && on(1) && on(3) && !on(4), "defaultValue seeds the cards");
  click(d.w("OptionCard", 0));
  check(on(0) && !on(1), "a single card is exclusive");
  click(d.w("OptionCard", 4));
  check(on(3) && on(4), "multiple cards toggle independently");
  click(d.w("OptionCard", 2));
  check(!on(2), "a disabled card cannot be picked");
  press(d);
  check(sentValue(d, "plan") == R"("free")" && sentValue(d, "addons") == R"(["a","b"])",
        "form sends the picks: plan=" + sentValue(d, "plan") + " addons=" + sentValue(d, "addons"));
}

// ───────────────────────────── Unknown components ─────────────────────────────

static void testUnknown() {
  section = "unknown component";
  Doc d(R"(root = Stack([CodeBlock("python", "x = 1")]))");
  check(d.unknown == std::vector<std::string>{"CodeBlock"}, "the host hook is called once");
  d.s->refresh(true);
  pump();
  check(d.unknown.size() == 1, "not again on the next refresh");
  check(d.s->layoutProblems().empty(), "framed layout");
  Doc img(R"(root = Stack([Image("a cat", "https://example.com/cat.png")]))");
  check(img.unknown == std::vector<std::string>{"Image"}, "no remote image: Image is left to the host");
  // Data-only components draw nothing on their own, as upstream.
  Doc data(R"(root = Stack([TextContent("x"), Series("s", [1]), Slice("a", 1), SelectItem("v", "l"), CheckBoxItem("c", "d", "n")]))");
  check(data.unknown.empty() && data.texts() == Texts{"x"}, "data-only components are silent: " + join(data.texts()));
}

// ───────────────────────────── Every library component, streaming ─────────────────────────────

// One program that uses every implemented component: the streamed rendering must equal the one-shot one.
static const char* kEverything = R"oui(root = Stack([h, tc, md, tags, sep, co, bs, form, choices, tbl, tabs, acc, bar, line, pie, other])
h = CardHeader("All", "components")
tc = TextContent("Body *text*", "small")
md = MarkDownRenderer("## Heading\n- item **one**\n- item two")
tags = Stack([Tag("one", null, "sm", "info"), Text("number", "42", "-3%", "metric", "md")], "row")
sep = Separator()
co = Callout("warning", "Careful", "Read this")
bs = Buttons([Button("Go"), Button("Stop", null, "secondary")])
form = Form("f", Buttons([Button("Send")]), [fa, fb, fc, fd])
fa = FormControl("Name", Input("n", "name"))
fb = FormControl("Text", TextArea("t"))
fc = FormControl("Pick", Select("p", [SelectItem("a", "Alpha")]))
fd = FormControl("Level", Slider("l", "continuous", 0, 10, 1, [4]), "a hint")
choices = Card([Form("g", Buttons([Button("Ok")]), [FormControl("c", CheckBoxGroup("c", [CheckBoxItem("A", "a", "a")])), FormControl("r", RadioGroup("r", [RadioItem("B", "b", "b")])), FormControl("s", SwitchGroup("s", [SwitchItem("C", "c", "c")]))])])
tbl = Table([Col("K", ["x", "y"]), Col("V", [Tag("tx"), Tag("ty")])])
tabs = Tabs([TabItem("1", "Tab one", [TextContent("first tab")]), TabItem("2", "Tab two", [TextContent("second tab")])])
acc = Accordion([AccordionItem("1", "Section", [TextContent("section body")])])
bar = BarChart(["a", "b"], [Series("s", [1, 2])])
line = LineChart(["a", "b"], [Series("s", [2, 1])])
pie = PieChart(["a", "b"], [1, 3])
other = Card([Steps([StepsItem("step", "details")])])
)oui";

static void testStreaming() {
  section = "streaming";
  Doc one(kEverything, 700, 600);
  sane(one, "everything at once");
  const std::string program = kEverything;
  std::mt19937 rng(7);
  for (int run = 0; run < 3; ++run) {
    openui::Stream stream(upstream());
    Fl_Double_Window win(700, 600, "stream");
    win.end();
    Surface s(&win, stream);
    s.useLibrary(upstream());
    win.show();
    pump();
    std::string problem;
    std::size_t pos = 0;
    while (pos < program.size()) {
      const std::size_t n = 1 + rng() % (run == 0 ? 3 : 40);
      stream.feed(std::string_view(program).substr(pos, n));
      pos += n;
      s.refresh(false);
      const auto p = s.layoutProblems();
      if (!p.empty() && problem.empty()) problem = p.front() + " after " + std::to_string(pos) + " bytes";
    }
    s.refresh(true);
    pump();
    check(problem.empty(), "valid layout after every chunk: " + problem);
    check(join(s.visibleTexts()) == join(one.texts()), "streamed rendering equals the one-shot one:\n  " + join(s.visibleTexts()) + "\n  " + join(one.texts()));
    win.hide();
  }
  pump();
}

// ───────────────────────────── Segmented replay: Tabs and Accordion ─────────────────────────────

// A document replayed in pieces: feed(), refresh(false) after each piece, then refresh(true).
struct Replay {
  std::unique_ptr<openui::Stream> stream;
  std::unique_ptr<Fl_Double_Window> win;
  std::unique_ptr<Surface> s;
  explicit Replay(int w = 760, int h = 600) {
    stream = std::make_unique<openui::Stream>(upstream());
    win = std::make_unique<Fl_Double_Window>(w, h, "replay");
    win->end();
    s = std::make_unique<Surface>(win.get(), *stream);
    s->useLibrary(upstream());
    win->show();
    pump();
  }
  ~Replay() {
    s.reset();
    win->hide();
    pump();
  }
  void feed(std::string_view piece) {
    s->feed(piece);
    s->refresh(false);
  }
  void finish() {
    s->refresh(true);
    pump();
  }
};

// Cuts `text` into pieces: fixed size, random sizes, or after every newline.
static std::vector<std::string> cut(const std::string& text, const std::string& how) {
  std::vector<std::string> out;
  if (how == "lines") {
    for (std::size_t pos = 0; pos < text.size();) {
      const std::size_t nl = text.find('\n', pos);
      const std::size_t end = nl == std::string::npos ? text.size() : nl + 1;
      out.push_back(text.substr(pos, end - pos));
      pos = end;
    }
    return out;
  }
  std::mt19937 rng(23);
  const std::size_t fixed = how.rfind("fixed", 0) == 0 ? static_cast<std::size_t>(std::atoi(how.c_str() + 5)) : 0;
  for (std::size_t pos = 0; pos < text.size();) {
    const std::size_t n = std::min(text.size() - pos, fixed ? fixed : 1 + rng() % 40);
    out.push_back(text.substr(pos, n));
    pos += n;
  }
  return out;
}

static const char* kDisclosure = R"oui(root = Stack([head, tabs, sep, faq])
head = CardHeader("Help", "Tabs and sections")
tabs = Tabs([t1, t2, t3, t4])
t1 = TabItem("one", "First", [TextContent("first tab body"), Tag("first tag")])
t2 = TabItem("two", "Second", [TextContent("second tab body")])
t3 = TabItem("three", "Third", [TextContent("third tab body"), TextContent("more third")])
t4 = TabItem("four", "Fourth", [TextContent("fourth tab body")])
sep = Separator()
faq = Accordion([q1, q2, q3, q4])
q1 = AccordionItem("a", "Question A", [TextContent("answer A")])
q2 = AccordionItem("b", "Question B", [TextContent("answer B")])
q3 = AccordionItem("c", "Question C", [TextContent("answer C")])
q4 = AccordionItem("d", "Question D", [TextContent("answer D")])
)oui";

static std::string upstreamScene(const char* name) { return slurp(fs::path(SOURCE_DIR) / "scenes-upstream" / name / "stream.oui"); }

// The tab headers and accordion headers are the first child of their widgets.
static Fl_Widget* tabHeader(Surface& s, int i) { return child(child(s.findWidget("Tabs"), 0), i); }
static Fl_Widget* sectionHeader(Surface& s, int i) { return child(s.findWidget("AccordionItem", i), 0); }

static void testSegmentedDisclosure() {
  section = "segmented Tabs/Accordion";
  const std::vector<std::pair<std::string, std::string>> programs = {{"disclosure", kDisclosure},
                                                                     {"03-tabs-accordion", upstreamScene("03-tabs-accordion")}};
  const std::vector<std::string> cuts = {"fixed1", "fixed7", "fixed64", "random", "lines"};
  for (const auto& [name, program] : programs) {
    Doc one(program, 760, 600);
    const std::string want = join(one.texts());
    check(!one.texts().empty() && one.has("Getting started") == (name == "03-tabs-accordion"), name + ": the one-shot reference is not empty");
    for (const auto& how : cuts) {
      Replay r;
      for (const auto& piece : cut(program, how)) r.feed(piece);
      r.finish();
      const std::string got = join(r.s->visibleTexts());
      check(got == want, name + " / " + how + ": final state equals the one-shot rendering:\n  " + got + "\n  " + want);
    }
  }

  // The user's choice during the stream stays, as long as it is still valid at the end.
  const std::string program = kDisclosure;
  {
    Doc pick(program, 760, 600);  // reference: the user opens the third tab and the third section
    click(tabHeader(*pick.s, 2));
    click(sectionHeader(*pick.s, 2));
    const std::string want = join(pick.texts());
    check(pick.has("third tab body") && pick.has("answer C") && !pick.has("answer A"), "reference: third tab and third section chosen");
    for (const auto& how : cuts) {
      Replay r;
      bool tabDone = false, sectionDone = false;
      for (const auto& piece : cut(program, how)) {
        r.feed(piece);
        if (!tabDone && tabHeader(*r.s, 2)) {
          click(tabHeader(*r.s, 2));
          tabDone = true;
        }
        if (!sectionDone && sectionHeader(*r.s, 2)) {
          if (!r.s->findWidget("AccordionItem", 3)) {  // the section being written is open: choose the same one again
            click(sectionHeader(*r.s, 2));
            click(sectionHeader(*r.s, 2));
          } else {
            click(sectionHeader(*r.s, 2));
          }
          sectionDone = true;
        }
      }
      r.finish();
      check(tabDone && sectionDone, how + ": the choices were made during the stream");
      const std::string got = join(r.s->visibleTexts());
      check(got.find("third tab body") != std::string::npos && got.find("answer C") != std::string::npos,
            how + ": a choice made during the stream is kept at the end:\n  " + got);
    }
  }
  {
    // A user who closed the open section keeps it closed until the end of the stream.
    Doc closed(program, 760, 600);
    click(sectionHeader(*closed.s, 0));
    const std::string want = join(closed.texts());
    check(!closed.has("answer A"), "reference: the first section was closed by the user");
    Replay r;
    bool did = false;
    for (const auto& piece : cut(program, "fixed7")) {
      r.feed(piece);
      if (!did && sectionHeader(*r.s, 3)) {  // the fourth section is being written, so it is the open one: close it
        click(sectionHeader(*r.s, 3));
        did = true;
      }
    }
    r.finish();
    check(did && join(r.s->visibleTexts()) == want, "a section closed by the user stays closed at the end:\n  " + join(r.s->visibleTexts()) + "\n  " + want);
  }
}

// ───────────────────────────── Scroll bar and content width ─────────────────────────────

// The width of the content must not depend on whether the page overflows the window: the vertical
// scroll bar appears mid-stream, and the content must not reflow when it does.
static void testStableContentWidth() {
  section = "content width";
  const std::string program = upstreamScene("01-dashboard");
  // The first of each type spans the page (a KPI card legitimately shrinks when its neighbour arrives in the row).
  const char* types[] = {"Stack", "CardHeader", "BarChart", "Table"};
  {
    Replay r(760, 500);
    std::map<std::string, int> first;  // width at first sight, by type
    std::string moved;
    bool fitsAtStart = false, overflowsAtEnd = false, sawLayout = false;
    for (const auto& piece : cut(program, "fixed40")) {
      r.feed(piece);
      if (r.s->contentHeight() <= 0) continue;
      if (!sawLayout) fitsAtStart = r.s->contentHeight() + 2 * openui_fltk::theme().margin <= r.s->viewportHeight();
      sawLayout = true;
      for (const char* t : types) {
        Fl_Widget* w = r.s->findWidget(t, 0);
        if (!w) continue;
        const auto it = first.find(t);
        if (it == first.end()) first[t] = w->w();
        else if (it->second != w->w() && moved.empty())
          moved = std::string(t) + " went from " + std::to_string(it->second) + " to " + std::to_string(w->w()) + " px at " +
                  std::to_string(r.s->contentHeight()) + " px of content";
      }
    }
    r.finish();
    overflowsAtEnd = r.s->contentHeight() + 2 * openui_fltk::theme().margin > r.s->viewportHeight();
    check(sawLayout && fitsAtStart && overflowsAtEnd, "the scene starts short and ends taller than the window, so the bar appears mid-stream");
    check(first.size() == 4, "the four reference widgets were seen while streaming");
    check(moved.empty(), "no reflow between two ticks after the first layout: " + moved);
  }
  {
    // The same document in a tall window (no bar) and a short one (bar): same content width.
    Doc tall(program, 760, 3000), shortWin(program, 760, 300);
    check(tall.s->contentHeight() + 2 * openui_fltk::theme().margin <= tall.s->viewportHeight() &&
              shortWin.s->contentHeight() + 2 * openui_fltk::theme().margin > shortWin.s->viewportHeight(),
          "one window holds the page, the other scrolls");
    check(tall.w("Stack") && shortWin.w("Stack") && tall.w("Stack")->w() == shortWin.w("Stack")->w(),
          "content width without a bar (" + std::to_string(tall.w("Stack") ? tall.w("Stack")->w() : -1) + ") equals the width with a bar (" +
              std::to_string(shortWin.w("Stack") ? shortWin.w("Stack")->w() : -1) + ")");
  }
}

// ───────────────────────────── Text metrics ─────────────────────────────

// Ink pixels of `draw` on a white 300x80 image.
template <class Draw>
static long inkPixels(Draw draw) {
  Fl_Image_Surface surf(300, 80);
  Fl_Surface_Device::push_current(&surf);
  fl_color(FL_WHITE);
  fl_rectf(0, 0, 300, 80);
  fl_color(FL_BLACK);
  draw();
  Fl_RGB_Image* img = surf.image();
  Fl_Surface_Device::pop_current();
  long n = 0;
  const uchar* p = reinterpret_cast<const uchar*>(img->data()[0]);
  const int depth = img->d(), line = img->ld() ? img->ld() : img->data_w() * depth;
  for (int y = 0; y < img->data_h(); ++y)
    for (int x = 0; x < img->data_w(); ++x) n += p[y * line + x * depth] < 200;
  delete img;
  return n;
}

// A box of the computed height must show as much ink as the same text drawn without any clip.
static void testDescenders() {
  section = "Text metrics";
  namespace c = openui_fltk::components;
  const std::string s = "Agjpqy_|";
  for (const int size : {10, 11, 12, 13, 14, 15, 18, 24}) {
    const long whole = inkPixels([&] {
      fl_font(FL_HELVETICA, size);
      fl_draw(s.c_str(), 10, 20, 280, 50, FL_ALIGN_LEFT | FL_ALIGN_TOP, nullptr, 0);
    });
    const long label = inkPixels([&] {
      const int h = c::lineHeight(FL_HELVETICA, size);
      c::drawLabel(s, 10, 20, 280, h, FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
    });
    const long wrapped = inkPixels([&] {
      const int h = c::wrappedHeight(s, FL_HELVETICA, size, 280);
      c::drawWrapped(s, 10, 20, 280, h);
    });
    check(whole > 0 && label == whole, "size " + std::to_string(size) + ": a one-line label keeps its descenders (" +
                                           std::to_string(label) + " of " + std::to_string(whole) + " pixels)");
    check(wrapped == whole, "size " + std::to_string(size) + ": wrapped text keeps its descenders (" +
                                std::to_string(wrapped) + " of " + std::to_string(whole) + " pixels)");
    check(c::lineHeight(FL_HELVETICA, size) > fl_height(), "size " + std::to_string(size) + ": a line box holds the ink");
  }
  // Markdown clips to the height it asked for: its last line must fit, whole, inside it.
  openui_fltk::setThemeMode(openui_fltk::ThemeMode::Light);  // dark ink on the white image
  for (const int size : {12, 14, 18}) {
    c::RichText t;
    t.set("gjpqy gjpqy gjpqy", size, false);
    const int h = t.layout(280);
    const long whole = inkPixels([&] { t.draw(10, 20); });
    const long boxed = inkPixels([&] {
      fl_push_clip(10, 20, 280, h);
      t.draw(10, 20);
      fl_pop_clip();
    });
    check(whole > 0 && boxed == whole, "size " + std::to_string(size) + ": markdown keeps its descenders (" +
                                           std::to_string(boxed) + " of " + std::to_string(whole) + " pixels)");
  }
  openui_fltk::setThemeMode(openui_fltk::ThemeMode::Dark);
}

static void testThemeAndReset() {
  section = "theme/reset";
  Doc d(kEverything, 700, 600);
  openui_fltk::setThemeMode(openui_fltk::ThemeMode::Light);
  pump();
  check(d.s->layoutProblems().empty(), "layout after switching to light");
  countColor(d, series(0));
  openui_fltk::setThemeMode(openui_fltk::ThemeMode::Dark);
  const int before = d.s->rebuilds();
  d.s->refresh(true);
  check(d.s->rebuilds() == before, "a second refresh rebuilds nothing");
  d.s->reset();
  pump();
  check(d.s->visibleTexts().empty(), "reset empties the surface");
}

// ───────────────────────────── Scenes ─────────────────────────────

static bool writeShot(Doc& d, const fs::path& out) {
  // The whole document: the window takes the content height (plus margins) for the capture.
  d.win->size(d.win->w(), std::min(d.s->contentHeight() + 2 * openui_fltk::theme().margin, 3000));
  pump();
  Fl_Image_Surface surf(d.win->w(), d.win->h());
  Fl_Surface_Device::push_current(&surf);
  surf.draw(d.win.get(), 0, 0);
  Fl_RGB_Image* img = surf.image();
  Fl_Surface_Device::pop_current();
  const bool ok = img && fl_write_png(out.string().c_str(), img) == 0;
  delete img;
  return ok;
}

static void testScenes(const fs::path& shotDir) {
  section = "scenes-upstream";
  std::vector<fs::path> dirs;
  for (const auto& e : fs::directory_iterator(fs::path(SOURCE_DIR) / "scenes-upstream"))
    if (e.is_directory()) dirs.push_back(e.path());
  std::sort(dirs.begin(), dirs.end());
  check(!dirs.empty(), "scenes-upstream holds at least one scene");
  for (const auto& dir : dirs) {
    const std::string name = dir.filename().string(), program = slurp(dir / "stream.oui");
    check(!slurp(dir / "prompt.txt").empty(), name + ": has a prompt");
    Doc d(program, 760, 600);
    sane(d, name);
    check(d.unknown.empty(), name + ": every component is drawn" + (d.unknown.empty() ? "" : ", not " + d.unknown.front()));
    // Many chunk sizes: every intermediate tree must lay out, and no widget may be left behind.
    std::mt19937 rng(11);
    for (int run = 0; run < 12; ++run) {
      openui::Stream stream(upstream());
      Fl_Double_Window win(run % 3 ? 760 : 320, 600, "scene-stream");
      win.end();
      Surface s(&win, stream);
      s.useLibrary(upstream());
      win.show();
      pump();
      std::string problem;
      for (std::size_t pos = 0; pos < program.size();) {
        const std::size_t n = 1 + rng() % (run < 4 ? 4 : 90);
        stream.feed(std::string_view(program).substr(pos, n));
        pos += n;
        s.refresh(false);
        const auto p = s.layoutProblems();
        if (!p.empty() && problem.empty()) problem = p.front() + " after " + std::to_string(std::min(pos, program.size())) + " bytes";
      }
      s.refresh(true);
      pump();
      check(problem.empty(), name + " run " + std::to_string(run) + ": " + problem);
      check(s.layoutProblems().empty(), name + " run " + std::to_string(run) + ": final layout");
      win.hide();
      pump();
    }
    if (!shotDir.empty()) {
      check(writeShot(d, shotDir / ("upstream-" + name + ".png")), name + ": capture");
      if (name == "01-dashboard") {
        openui_fltk::setThemeMode(openui_fltk::ThemeMode::Light);
        pump();
        check(writeShot(d, shotDir / ("upstream-" + name + "-light.png")), name + ": light capture");
        openui_fltk::setThemeMode(openui_fltk::ThemeMode::Dark);
      }
    }
  }
}

// Which upstream components the renderer draws itself (not through the unknown frame).
static void coverage() {
  for (const auto& [name, spec] : upstream().components) {
    // One instance with no arguments, as a child of an unknown-proof slot, is enough to ask the registry.
    openui::Stream stream(upstream());
    Fl_Double_Window win(200, 200, "coverage");
    win.end();
    Surface s(&win, stream);
    bool drawn = true;
    s.hooks().unknownComponent = [&](const std::string&, const openui::Value&) { drawn = false; };
    std::string args;
    for (std::size_t i = 0; i < spec.props.size(); ++i) {
      const auto& p = spec.props[i];
      if (!p.required) break;
      const std::string type = p.schema.value("type", "");
      args += std::string(i ? ", " : "") +
              (p.schema.contains("enum") ? p.schema["enum"][0].dump()
               : type == "string"         ? "\"x\""
               : type == "number"         ? "1"
               : type == "boolean"        ? "true"
               : type == "array"          ? "[]"
               : p.schema.contains("$ref") ? std::string(p.schema["$ref"].get<std::string>()).substr(8) + "()"
                                           : "\"x\"");
    }
    stream.feed("root = Stack([" + name + "(" + args + ")])");
    s.refresh(true);
    const bool rendered = s.findWidget(name) != nullptr;
    std::printf("%s %s\n", name.c_str(), !rendered ? "dropped-by-validation" : drawn ? "registered" : "unknown-frame");
  }
}

int main(int argc, char** argv) {
  std::setvbuf(stdout, nullptr, _IOLBF, 0);
  Fl::screen_scale(0, 1);
  if (argc > 1 && !std::strcmp(argv[1], "--coverage")) { coverage(); return 0; }
  testDescenders();
  testStack();
  testCard();
  testTextBlocks();
  testTagSeparator();
  testCallout();
  testMarkdown();
  testButtons();
  testForm();
  testFormActions();
  testUnboundFields();
  testSecrets();
  testSecretNullBinding();
  testValidationMessages();
  testSlider();
  testChoices();
  testSessionFields();
  testSessionNullBindings();
  testBoundFields();
  testChoiceFormActions();
  testTextCallout();
  testTagBlock();
  testEntityList();
  testSteps();
  testListBlock();
  testCarousel();
  testChips();
  testOptionCards();
  testTable();
  testTabs();
  testAccordion();
  testCharts();
  testUnknown();
  testStreaming();
  testSegmentedDisclosure();
  testStableContentWidth();
  testThemeAndReset();
  fs::path shots;
  for (int i = 1; i + 1 < argc; ++i)
    if (!std::strcmp(argv[i], "--shot-dir")) shots = argv[i + 1];
  testScenes(shots);
  std::printf("%d checks, %d failed\n", checks, failures);
  return failures ? 1 : 0;
}

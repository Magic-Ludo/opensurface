#!/usr/bin/env python3
"""Everything a user can read is in English.

    python3 tests/test_ui_language.py     # binary: build/opensurface (or $OPENSURFACE_BIN)

Two layers, no display needed:
  - the string literals of the production sources (the only way to reach the labels of the demo window);
  - the messages the binary really prints.
"""
import json
import os
import re
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BIN = os.environ.get("OPENSURFACE_BIN", str(ROOT / "build" / "opensurface"))
LIB = str(ROOT / "fixtures" / "upstream-1.0" / "library.json")

# French words that are not also English words. Accents alone miss most of them.
FRENCH_WORDS = """
actif afficher ajouter ancienne annuler argument_en arreter aucun aucune attend attendu attente avec basculer bornes
borne booleen caracteres champ champs charger chargement chemin choisir choix clair cliquer cliquez composants
connexion copier cours dans demarrer depuis des disque disponible du echec ecran ensemble entier envoyer epingle
epingler erreur est et etat etiquettes facultatifs fermer fichier fenetre fenetres formulaire gestionnaire graine
gris hors impossible inconnu inconnue indisponible jour jours la lancer le les libelle ligne manquant masquer
memoire mesure mesures mettre mis modifier moniteur morceau morceaux mot noms nouveau objet obligatoire octets
orpheline ou pas passe pour precedent precedente pret profondeur quitter racine rafraichir recommencer rejeu
rejouer relancer relancez rendu repli reponds reponse reprendre requis resolue rouge saisie saisir sans semaine
sombre sont sous suivant suivante supportee supprimer sur systeme tableau tache termine terminer texte tous trop
une uniquement valeur valider valides vert vide vitesse voir vont votre
""".split()
FRENCH_RE = re.compile(r"(?<![\w$.-])(" + "|".join(FRENCH_WORDS) + r")(?![\w-])", re.I)
ACCENT_RE = re.compile(r"[àâäçéèêëîïôöùûüœÀÂÄÇÉÈÊËÎÏÔÖÙÛÜŒ]")
FRENCH_SPACING_RE = re.compile(r"[A-Za-z)] [:;] ")  # "Volume : 40", "(PowerShell) : $env:"
# A string with a "?" before the colon is an OpenUI ternary, not French typography.
TERNARY_RE = re.compile(r"\?.* : ")

# Literals that are not shown to anyone: French answers that a [y/N] question still accepts.
NOT_SHOWN = {"oui"}

TOKEN_RE = re.compile(r'//[^\n]*|/\*.*?\*/|R"([A-Za-z_]*)\((.*?)\)\1"|"((?:\\.|[^"\\\n])*)"|\'(?:\\.|[^\'\\\n])\'',
                      re.S)


def unescape(literal):
    """C string escapes decoded as UTF-8: a label written "\\xC3\\x89pingle" reads "Épingle"."""
    out = bytearray()
    i = 0
    while i < len(literal):
        if literal[i] == "\\" and i + 1 < len(literal):
            code = literal[i + 1]
            if code == "x":
                out.append(int(literal[i + 2:i + 4], 16))
                i += 4
                continue
            out += {"n": b"\n", "t": b"\t", "r": b"\r"}.get(code, code.encode())
            i += 2
            continue
        out += literal[i].encode()
        i += 1
    return out.decode("utf-8", errors="replace")


def production_sources():
    for folder in ("cli", "renderer/fltk", "examples"):
        for path in sorted((ROOT / folder).rglob("*")):
            name = path.name
            if "tests" in path.parts or name.endswith(("_test.cpp", "selftest.cpp")):
                continue
            if path.suffix in (".cpp", ".hpp", ".oui", ".json"):
                yield path


def user_facing_strings(path):
    text = path.read_text(encoding="utf-8")
    if path.suffix in (".oui", ".json"):
        for number, line in enumerate(text.splitlines(), 1):
            yield number, line
        return
    for match in TOKEN_RE.finditer(text):
        line = text.count("\n", 0, match.start()) + 1
        if match.group(2) is not None:
            yield line, match.group(2)
        elif match.group(3) is not None:
            yield line, unescape(match.group(3))


class Sources(unittest.TestCase):
    def test_no_french_in_the_strings_of_the_production_sources(self):
        found = []
        for path in production_sources():
            for line, value in user_facing_strings(path):
                if value in NOT_SHOWN or "#include" in value:
                    continue
                hits = [m.group(0) for m in FRENCH_RE.finditer(value)] + ACCENT_RE.findall(value)
                if path.suffix != ".json" and not TERNARY_RE.search(value):
                    hits += FRENCH_SPACING_RE.findall(value)
                if hits:
                    found.append(f"{path.relative_to(ROOT)}:{line}: {hits} in {value!r}")
        self.assertEqual(found, [], "\n" + "\n".join(found))


class Messages(unittest.TestCase):
    """What the binary prints. No window is opened."""

    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        self.config = Path(self._tmp.name)
        self.widgets = self.config / "opensurface" / "widgets"
        self.widgets.mkdir(parents=True)

    def tearDown(self):
        self._tmp.cleanup()

    def run_bin(self, *args, stdin=""):
        env = {k: v for k, v in os.environ.items()
               if not k.startswith("OPENSURFACE_") and k not in ("DISPLAY", "WAYLAND_DISPLAY")}
        env["XDG_CONFIG_HOME"] = str(self.config)
        proc = subprocess.run([BIN, *args], env=env, input=stdin, capture_output=True, text=True, timeout=60)
        return proc.returncode, proc.stdout + proc.stderr

    def widget(self, name="demo", **changes):
        data = {"version": 1, "name": name, "source": 'root = Stack([a])\na = Text("Alpha")', "libraryId": "fixtures"}
        data.update(changes)
        path = self.widgets / f"{name}.owidget"
        path.write_text(json.dumps(data), encoding="utf-8")
        return path

    def test_command_line_errors(self):
        for args, expected in [
            (["frobnicate"], "unknown command: frobnicate"),
            (["pin", "x", "--nope"], "unknown option: --nope"),
            (["pin", "x", "y"], "unexpected argument: y"),
            (["pin", "x", "--scale"], "--scale needs a value"),
            (["pin", "x", "--scale", "big"], "--scale expects a number > 0 (e.g. 1.5)"),
            (["demo", "--nope"], "unknown option: --nope"),
            (["demo", "a", "b"], "unexpected argument: b"),
            (["demo", "--seed"], "--seed needs a value"),
            (["demo", "--chunk", "9:1"], "--chunk expects MIN:MAX with 1 <= MIN <= MAX"),
            (["demo", "--speed", "x3"], "--speed expects x1, x2 or x4"),
            (["demo", "--scale", "big"], "--scale expects a number > 0 (e.g. 1.5)"),
        ]:
            with self.subTest(args=args):
                code, output = self.run_bin(*args)
                self.assertEqual(code, 2, output)
                self.assertIn(expected, output)

    def test_selftest_core_report(self):
        code, output = self.run_bin("demo", "--selftest-core", "--scenes", str(ROOT / "scenes"))
        self.assertEqual(code, 0, output)
        self.assertIn("(chunked replay == one-shot parse)", output)

    def test_refused_widget_files_say_why_in_english(self):
        window = {"w": 400, "h": 300}
        cases = [
            ({"prompt": 3}, "not a string: prompt"),
            ({"version": "1"}, "version: integer required"),
            ({"version": 2}, "unsupported version (expected 1)"),
            ({"source": ""}, "source: empty"),
            ({"theme": 1}, "theme: string expected"),
            ({"theme": "blue"}, "theme: dark or light expected"),
            ({"state": []}, "state: object expected"),
            ({"state": {"$a": {"exec": 1}}}, "state: executable field refused: exec"),
            ({"state": {"$a": [[[[[[[[[[[1]]]]]]]]]]]}}, "state: nested too deeply"),
            ({"window": 1}, "window: object expected"),
            ({"window": {**window, "exec": 1}}, "window: executable field refused: exec"),
            ({"window": {**window, "w": "wide"}}, "window.w: integer expected"),
            ({"window": {**window, "w": 5}}, "window.w: out of range"),
            ({"window": {**window, "x": 1}}, "window: x and y go together"),
            ({"window": {**window, "pinned": 1}}, "window.pinned: boolean expected"),
            ({"shell": "x"}, "executable field refused: shell"),
            ({"source": "root = Stack([zz])"}, "source: "),
            ({"source": 'root = Stack([a])\na = Text("x")\nb = Text("y")'}, "source: orphan statement: b"),
        ]
        for changes, expected in cases:
            with self.subTest(changes=changes):
                code, output = self.run_bin("run", str(self.widget(**changes)), "--lib", LIB)
                self.assertEqual(code, 2, output)
                self.assertIn(expected, output)
        for content, expected in [("", ".owidget file is empty"), ("[]", "JSON root: object expected"),
                                  (" " * (300 * 1024), ".owidget file too large (limit 256 KiB)")]:
            with self.subTest(expected=expected):
                path = self.widgets / "raw.owidget"
                path.write_text(content, encoding="utf-8")
                code, output = self.run_bin("run", str(path), "--lib", LIB)
                self.assertEqual(code, 2, output)
                self.assertIn(expected, output)

    def test_list_and_unpin(self):
        self.widget("good")
        self.widget("bad", version=2)
        code, output = self.run_bin("list", "--lib", LIB)
        self.assertEqual(code, 0, output)
        self.assertIn("widget ignored (bad.owidget): unsupported version", output)
        code, output = self.run_bin("unpin", "absent")
        self.assertEqual(code, 2, output)
        self.assertIn("(valid names: bad, good)", output)

    def test_reset_confirmation_question(self):
        self.widget("good")
        code, output = self.run_bin("reset", "--all", "--widgets", stdin="n\n")
        self.assertIn("confirm the reset? [y/N]", output)
        self.assertTrue((self.widgets / "good.owidget").exists())


if __name__ == "__main__":
    unittest.main()

#!/usr/bin/env python3
"""Builds the book: python3 build.py [chapter key ...] [--no-pdf]

The code in the book is the code that runs. Every listing in chapters/*.tex that follows a line

    %! name from=other mesh=Quad cam=0,0,1.18 time=2

is put on top of the shader `from`, compiled and drawn by Shady. The result is
  projects/<chapter>/<chapter>.shady   every step as a shader that the reader can open
  figures/<chapter>-<name>.jpg         its picture, for \\shot{name}{caption}
A line "%= name from=other p._Size=3" only draws a picture, with other settings.

Needs shady (SHADY=path, else ../build/shady or the PATH), Pillow, and pdflatex for the PDF.
"""
import concurrent.futures, hashlib, io, json, os, re, shutil, subprocess, sys
from pathlib import Path
from PIL import Image

HERE = Path(__file__).resolve().parent
CHAPTERS, PROJECTS, FIGURES = HERE / "chapters", HERE / "projects", HERE / "figures"
SHADY = os.environ.get("SHADY") or next((str(p) for p in [HERE.parent / "build/shady"] if p.exists()), "shady")
SHADY_BUILD = os.path.getmtime(shutil.which(SHADY) or sys.exit("Shady was not found, set SHADY=path"))  # a new build draws everything again
STAGES = ["ComputeInstance", "DisplaceVertex", "DisplaceNormal", "ShadeFragment", "LitSurface", "PostProcess"]
BALL = {"mesh": "Sphere", "subdivision": 2, "instances": 1, "sendInstances": False, "extrudeAmount": 0,
        "camera": [0.7, 0.4, 1.5], "clearColor": [0.13, 0.14, 0.17]}
CANVAS = BALL | {"mesh": "Quad", "subdivision": 0, "camera": [0, 0, 1.18]}
KEYS = {"cam": "camera", "sub": "subdivision", "inst": "instances", "spread": "instanceSpread", "extrude": "extrudeAmount",
        "clear": "clearColor", "color": "baseColor"}


def blank_source():
    """Shady's own Blank template, so that the book follows the app."""
    request = [{"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-06-18"}},
               {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {"name": "create_project", "arguments": {
                   "name": "blank", "folder": str(FIGURES / "tmp"), "template": "Blank"}}}]
    shutil.rmtree(FIGURES / "tmp", ignore_errors=True)
    (FIGURES / "tmp").mkdir(parents=True)
    env = os.environ | {"XDG_DATA_HOME": str(FIGURES / "tmp")}  # not among the user's recent projects
    out = subprocess.run([SHADY, "--mcp"], input="".join(json.dumps(r) + "\n" for r in request), text=True, capture_output=True, env=env)
    file = FIGURES / "tmp/blank/blank.slang"
    if not file.exists():
        sys.exit("Shady 0.6 or later is needed: " + out.stdout + out.stderr)
    return file.read_text()


def pieces(code):
    """Splits functions and structs, each with the comments above it: [(name, text)]."""
    found, block, name = [], [], None
    for line in code.strip("\n").split("\n"):
        block.append(line)
        head = re.match(r"(?:struct (\w+)|\w+ (\w+)\()", line)
        if head and name is None:
            name = head[1] or head[2]
        if line in ("}", "};") or (name and line.startswith(name)):
            found.append((name, "\n".join(block).strip("\n")))
            block, name = [], None
    if "".join(block).strip():
        raise ValueError("not a whole function:\n" + "\n".join(block))
    return found


class Shader:
    """A listing on top of all the listings before it."""

    def __init__(self, base=None):
        self.functions = dict(base.functions) if base else {}
        self.params = dict(base.params) if base else {}
        self.textures = dict(base.textures) if base else {}
        self.members = dict(base.members) if base else {}
        self.settings = json.loads(json.dumps(base.settings)) if base else {}
        self.size, self.frames, self.scale = (base.size, base.frames, base.scale) if base else ("600x600", 1, 2)

    def add(self, code):
        parts = re.split(r"^// -+ (Params|Textures|ShadyInstance|Functions) -+$\n?", "// ---- Functions ----\n" + code, flags=re.M)
        for section, text in zip(parts[1::2], parts[2::2]):
            if section == "Functions":
                for name, body in pieces(text) if text.strip() else []:
                    self.functions[name] = body
                    for one, other in (("ShadeFragment", "LitSurface"), ("LitSurface", "ShadeFragment")):
                        if name == one:
                            self.functions.pop(other, None)
                continue
            store = {"Params": self.params, "Textures": self.textures, "ShadyInstance": self.members}[section]
            for line in filter(str.strip, text.split("\n")):
                store[re.search(r"\((\w+)" if section == "Textures" else r"\w+ (\w+);", line)[1]] = line.strip()

    def source(self, blank, title):
        helpers, done = [], set()

        def visit(name):
            if name in done:
                return
            done.add(name)
            for word in re.findall(r"\w+", re.sub(r"//.*", "", self.functions[name])):
                if word in self.functions and word not in STAGES:
                    visit(word)
            helpers.append(name)

        for name in self.functions:
            if name not in STAGES:
                visit(name)
        order = helpers + [s for s in STAGES if s in self.functions]
        text = blank

        def cut(first, last, new):
            nonlocal text
            start = text.index(first)
            text = text[:start] + new + text[text.index(last, start):]

        cut("// Blank", "//\n", "// " + title + "\n")
        if self.members:
            text = text.replace("  // rgb = tint,     w = extrusion along the normal\n", "  // rgb = tint,     w = extrusion along the normal\n"
                                + "".join("    " + m + "\n" for m in self.members.values()), 1)
        cut("// Compute stage", "// @portable-end", "\n\n".join(self.functions[n] for n in order) + "\n")
        text = text.replace("    float2 _ViewportSize;\n", "    float2 _ViewportSize;\n" + "".join("    " + p + "\n" for p in self.params.values()), 1)
        text = text.replace("SHADY_TEXTURE(Main, 0)\n", "SHADY_TEXTURE(Main, 0)\n" + "".join(t + "\n" for t in self.textures.values()), 1)
        return text

    def configure(self, words):
        for word in words:
            key, value = word.split("=", 1)
            if key == "drop":
                for name in value.split(","):
                    for store in (self.functions, self.params, self.textures, self.members):
                        store.pop(name, None)
            elif key == "size":
                self.size = value
            elif key == "frames":
                self.frames = int(value)
            elif key == "inst":
                self.settings.update(instances=int(value), sendInstances=int(value) > 1)
            elif key == "ss":
                self.scale = int(value)
            elif key.startswith("p."):
                numbers = [float(v) for v in value.split(",")]
                self.settings.setdefault("parameters", {})[key[2:]] = numbers + [0] * (4 - len(numbers))
            elif key.startswith("tex."):
                path = "../../textures/" + value
                if key == "tex._MainTex":
                    self.settings["texture"] = path
                else:
                    self.settings.setdefault("textures", {})[key[4:]] = path
            else:
                try:
                    data = json.loads("[" + value + "]")
                    self.settings[KEYS.get(key, key)] = data if len(data) > 1 else data[0]
                except ValueError:
                    self.settings[KEYS.get(key, key)] = value


def read_chapters(blank):
    """{chapter: {name: (shader, title or None for a picture only)}}"""
    all_shaders = {}
    canvas, ball = Shader(), Shader()
    code = blank[blank.index("// Compute stage"):blank.index("// @portable-end")]
    for shader, settings in ((canvas, CANVAS), (ball, BALL)):
        shader.add(code)
        shader.settings = dict(settings)
    ball.size = "800x600"
    all_shaders["start"] = {"canvas": (canvas, "A square canvas that faces you"), "ball": (ball, "A ball")}
    for file in sorted(CHAPTERS.glob("*.tex")):
        chapter, text = file.stem, file.read_text()
        mine = all_shaders[chapter] = {}
        for match in re.finditer(r"^%([!=]) (\w+) from=(\S+)(.*)\n", text, re.M):
            kind, name, base, words = match.groups()
            where, _, base_name = base.rpartition("/")
            try:
                parent = (all_shaders[where] if where else all_shaders["start"] if base in ("canvas", "ball") else mine)[base_name][0]
                shader = Shader(parent)
                shader.configure(words.split())
                title = None
                if kind == "!":
                    listing = re.compile(r"\\begin\{slang\}(?:\[unbreakable\])?\{([^\n]*)\}\n(.*?)\\end\{slang\}", re.S).match(text, match.end())
                    if not listing:
                        raise ValueError("no listing after it")
                    title = re.sub(r"\\code\{(.*?)\}", r"\1", listing[1]).replace("\\_", "_").replace("$", "").replace("--", "-")
                    shader.add(listing[2])
                if name in mine:
                    raise ValueError("the name is used twice")
                mine[name] = (shader, title)
            except (KeyError, ValueError, TypeError) as problem:
                sys.exit(f"{file.name}: {name}: {problem!r}")
    return all_shaders


def lint(name, source):
    """The rules for code that has to work in every engine."""
    code = re.sub(r"//.*", "", source[source.index("// @portable-begin"):source.index("// @portable-end")])
    for pattern, why in ((r"\b_(Scale|InstanceSpread|InstanceCount|ExtrudeAmount|Time|BaseColor)\b", "only exists in the preview"),
                         (r"\b(mul|fmod|atan2|rsqrt|static|half\d?|int[234]|uint[234]|bool[234]|let|var)\b", "is not portable"),
                         (r"\bfloat[234]\((?:-?[\d.]+|\w+)\)", "needs every component"),
                         (r"\bfloat \w+ = -?\d+;", "needs a decimal point"),
                         (r"\b(?:float\d?|int|uint|bool) (?:flat|smooth|sample|input|output|filter|point|line|triangle|linear|pass|matrix|vector|texture|active|common|patch|buffer|shared|noise)\b", "is a reserved word somewhere")):
        for hit in re.finditer(pattern, code):
            print(f"warning: {name}: {hit[0]!r} {why}")


def draw(job):
    project, shader_name, picture, shader = job
    stamp = picture.with_suffix(".stamp")
    source = (project.parent / (shader_name + ".slang")).read_text()
    digest = hashlib.sha256((source + json.dumps(shader.settings, sort_keys=True) + shader.size + str((shader.frames, shader.scale, SHADY_BUILD))).encode()).hexdigest()
    if picture.exists() and stamp.exists() and stamp.read_text() == digest:
        return None
    width, height = map(int, shader.size.split("x"))
    raw = picture.with_suffix(".png")
    raw.unlink(missing_ok=True)
    command = [SHADY, "--render", str(project), str(raw), "--shader", shader_name, "--frames", str(shader.frames),
               "--size", f"{width * shader.scale}x{height * shader.scale}"]
    out = subprocess.run(command, capture_output=True, text=True)
    if out.returncode or not raw.exists():
        return f"{picture.stem}: {out.stderr.strip()[:1500]}"
    with Image.open(raw) as image:  # drawn larger, for smooth edges
        image.convert("RGB").resize((width, height), Image.LANCZOS).save(picture, quality=90)
    raw.unlink()
    stamp.write_text(digest)
    return f"warning: {picture.stem}: {out.stderr.strip()[:600]}" if "warning" in out.stderr else None


def main():
    only = [a for a in sys.argv[1:] if not a.startswith("--")]
    FIGURES.mkdir(exist_ok=True)
    if not (HERE / "textures").exists():
        subprocess.run([sys.executable, str(HERE / "make_textures.py")], check=True)
    blank = blank_source()
    jobs = []
    for chapter, shaders in read_chapters(blank).items():
        if not shaders or (only and chapter not in only):
            continue
        folder = PROJECTS / chapter
        shutil.rmtree(folder, ignore_errors=True)
        folder.mkdir(parents=True)
        entries = []
        for name, (shader, title) in shaders.items():
            if title is None:  # a picture only: a project of its own, that the reader does not need
                project = FIGURES / "tmp" / f"{chapter}-{name}.shady"
                settings = json.loads(json.dumps(shader.settings).replace("../../textures/", "../../textures/"))
                (project.parent / f"{chapter}-{name}.slang").write_text(shader.source(blank, name))
                project.write_text(json.dumps({"shady": 1, "shader": f"{chapter}-{name}.slang"} | settings))
                jobs.append((project, f"{chapter}-{name}", FIGURES / f"{chapter}-{name}.jpg", shader))
                continue
            source = shader.source(blank, title)
            lint(f"{chapter}/{name}", source)
            (folder / (name + ".slang")).write_text(source)
            entries.append({"shader": name + ".slang"} | shader.settings)
            jobs.append((folder / (chapter + ".shady"), name, FIGURES / f"{chapter}-{name}.jpg", shader))
        (folder / (chapter + ".shady")).write_text(json.dumps({"shady": 2, "active": 0, "shaders": entries}, indent=1) + "\n")
    failed = 0
    with concurrent.futures.ThreadPoolExecutor(6) as pool:
        for problem in pool.map(draw, jobs):
            if problem:
                print(problem)
                failed += not problem.startswith("warning")
    print(f"{len(jobs)} shaders, {failed} failed")
    shutil.rmtree(FIGURES / "tmp", ignore_errors=True)
    if failed:
        sys.exit(1)
    if "--no-pdf" not in sys.argv:
        subprocess.run(["latexmk", "-pdf", "-interaction=nonstopmode", "-halt-on-error", "-quiet", "shader-book.tex"], cwd=HERE, check=True)


main()

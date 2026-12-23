// AnkiNX's additions to MiTeX: commands and environments MathJax has (with
// the extensions Anki loads) and MiTeX doesn't, or that it draws wrongly.
// After a change here or in latex/standard.typ, commands.json is made again:
// src/math.rs, command_table_is_current.
#import "prelude.typ": *
#import "latex/standard.typ": get-tex-color

#let str-of(it) = if type(it) == str { it } else if it == none { "" } else if it.has("text") { it.text } else if it.has("children") {
  it.children.map(str-of).join("")
} else if it.has("body") { str-of(it.body) } else { "" }
// "1.5em", "3pt", "0.2ex", "18mu" as a length (0pt: not one).
#let length-of(it) = {
  let found = str-of(it).replace("−", "-").match(regex("^\s*(-?[\d.]+)\s*(em|ex|pt|px|cm|mm|in|mu|pc)\s*$"))
  if found == none { return 0pt }
  let (n, unit) = found.captures
  float(n) * (em: 1em, ex: 0.45em, pt: 1pt, px: 0.75pt, cm: 1cm, mm: 1mm, "in": 1in, mu: 1em / 18, pc: 12pt).at(unit)
}
#let second = (_, it) => it
#let limits-handle(alias, wrap) = define-cmd(1, alias: alias, handle: it => math.limits(wrap(it)))
#let ignore-sym = define-sym("")
#let last = (..args) => args.pos().last()
// A box drawn in the formula's colour.
#let framed(sides, inset: 0.3em, radius: 0em, it) = context {
  let line = 0.04em + text.fill
  let stroke = if sides == auto { line } else { sides.map(side => (side, line)).to-dict() }
  box(stroke: stroke, inset: inset, radius: radius, it)
}
#let enclosed(notation, it) = {
  let notation = str-of(notation)
  let has(name) = notation.contains(name)
  if has("updiagonalstrike") or has("updiagonalarrow") { it = math.cancel(it) }
  if has("downdiagonalstrike") { it = math.cancel(it, inverted: true) }
  if has("horizontalstrike") { it = math.cancel(it, angle: 90deg) }
  if has("circle") { return framed(auto, radius: 50%, $it$) }
  if has("roundedbox") { return framed(auto, radius: 0.3em, $it$) }
  if has("box") { return framed(auto, $it$) }
  let sides = ("left", "right", "top", "bottom").filter(has)
  if sides.len() > 0 { framed(sides, $it$) } else { it }
}
#let on-colour(model, colour, it) = {
  let fill = get-tex-color(model, colour)
  if fill == none { it } else { box(fill: fill, inset: 0.15em, radius: 0.05em, it) }
}
// An arrow as long as what is written over it, or under it (`[...]`).
#let arrow-handle(name, arrow) = define-glob-cmd("{,b}t", "mitex" + name, handle: (..args) => {
  let over = args.pos().last()
  // (with its brackets)
  let under = if args.pos().len() > 1 { args.pos().first().children.slice(1, -1).join() }
  // (as wide as the text and a bit, never shorter than the arrow itself)
  let width = context {
    let widest = calc.max(..(over, under).filter(it => it != none).map(it => measure($script(it)$).width))
    $stretch(#arrow, size: #calc.max(widest + 0.8em.to-absolute(), 1.4em.to-absolute()))$
  }
  math.class("relation", math.attach(math.limits(width), t: over, b: under))
})
#let under-arrow(arrow) = define-cmd(1, handle: it => $limits(it)_(#context $stretch(#arrow, size: #measure($it$).width)$)$)

// Typst sets the cells of a matrix one size smaller, as in a fraction: in a
// formula within the text they would be tiny. LaTeX keeps the text's size.
#let matrix(size: math.display, ..args) = size(math.mat(column-gap: 0.9em, row-gap: 0.3em, ..args))
#let matrix-env(delim) = define-env(none, kind: "is-matrix", alias: none, handle: matrix.with(delim: delim))
#let cases-of(reverse: false, cell: it => it, ..args) = math.display(
  math.cases(reverse: reverse, ..args.pos().map(it => $& #cell(it)$)),
)

// \begin{array}{r|c}: a matrix with each column's alignment and the lines. The
// rows are arrays, or the only row's cells. \hline is `hline-mark`, at the
// start of the row below it.
#let hline-mark = metadata("hline")
#let children-of(it) = if type(it) == content and it.has("children") { it.children } else { (it,) }
#let array-of(arg0: none, size: math.display, ..args) = {
  let rows = args.pos()
  if rows.len() == 0 { return [] }
  if rows.any(row => type(row) == array) {
    rows = rows.map(row => if type(row) == array { row } else { (row,) })
  } else { rows = (rows,) }

  let (aligns, vlines) = ((), ())
  for c in str-of(arg0).clusters() {
    if c in ("l", "c", "r") { aligns.push(c) } else if c == "|" { vlines.push(aligns.len()) }
  }
  let hlines = ()
  let cells = ()
  for row in rows {
    let first = children-of(row.first())
    if first.contains(hline-mark) { hlines.push(cells.len()) }
    let first = first.filter(it => it != hline-mark).join()
    let row = (if first == none { [] } else { first }, ..row.slice(1))
    let empty = row.len() == 1 and children-of(row.first()).all(it => it in ([], [ ], [#math.zws]))
    if not empty { cells.push(row) }
  }
  if cells.len() == 0 { return [] }
  let width = calc.max(..cells.map(row => row.len()))
  let height = cells.len()
  // The lines around it: room for them is made in the outer cells, so that the
  // lines between the cells reach them.
  let room = (
    left: if 0 in vlines { 0.45em }, right: if width in vlines { 0.45em },
    top: if 0 in hlines { 0.25em }, bottom: if height in hlines { 0.25em },
  )
  let sides = room.keys().filter(side => room.at(side) != none)
  let aligned = cells.enumerate().map(((y, row)) => range(width).map(i => {
    let cell = row.at(i, default: [])
    let outer = (left: i == 0, right: i == width - 1, top: y == 0, bottom: y == height - 1)
    let inset = sides.filter(side => outer.at(side)).map(side => (side, room.at(side)))
    if inset.len() > 0 { cell = box(inset: inset.to-dict(), $cell$) }
    let to = aligns.at(i, default: aligns.at(-1, default: "c"))
    if to == "l" { $& #cell$ } else if to == "r" { $#cell &$ } else { cell }
  }))
  let inside(lines, end) = lines.dedup().filter(at => at > 0 and at < end)
  let grid = matrix(
    size: size,
    delim: none,
    row-gap: if size == math.inline { 0.1em } else { 0.4em },
    augment: (hline: inside(hlines, height), vline: inside(vlines, width)),
    ..aligned,
  )
  if sides.len() > 0 { framed(sides, inset: 0em, $grid$) } else { grid }
}
#let rows-of(args) = {
  let rows = args.pos()
  if rows.any(row => type(row) == array) { rows.map(row => if type(row) == array { row } else { (row,) }) } else { (rows,) }
}

#let upright-greek = (
  "alpha", "beta", "gamma", "delta", "zeta", "eta", "theta", "iota", "kappa", "lambda", "mu", "nu", "xi",
  "pi", "rho", "sigma", "tau", "upsilon", "chi", "psi", "omega",
  "Gamma", "Delta", "Theta", "Lambda", "Xi", "Pi", "Sigma", "Upsilon", "Phi", "Psi", "Omega",
)

#let (spec, scope) = process-spec((
  // Boxes and links: what they show.
  boxed: define-cmd(1, handle: it => framed(auto, $display(it)$)),
  fbox: define-cmd(1, handle: it => framed(auto, $it$)),
  colorbox: define-glob-cmd("{,b}tt", "#mitexcolorbox", handle: on-colour),
  tag: define-cmd(1, handle: it => $quad quad (upright(it))$),
  mbox: define-cmd(1, alias: "#textmath"),
  require: define-cmd(1, handle: (..args) => []),
  href: define-cmd(2, handle: second),
  class: define-cmd(2, handle: second),
  cssId: define-cmd(2, handle: second),
  style: define-cmd(2, alias: "mitexstyle", handle: second),
  bbox: define-glob-cmd("{,b}t", "bbox", handle: last),
  enclose: define-cmd(2, handle: enclosed),
  mathllap: define-cmd(1, handle: it => box(width: 0pt, align(right, $it$))),
  mathrlap: define-cmd(1, handle: it => box(width: 0pt, $it$)),
  llap: define-cmd(1, alias: "mathllap"),
  rlap: define-cmd(1, alias: "mathrlap"),
  rule: define-glob-cmd("{,b}tt", "mitexrule", handle: (..args) => {
    let (width, height) = args.pos().slice(-2).map(length-of)
    context box(width: width, height: height, fill: text.fill)
  }),
  hspace: define-cmd(1, handle: it => h(length-of(it))),
  "hspace*": define-cmd(1, alias: "hspace"),
  mspace: define-cmd(1, alias: "hspace"),
  vspace: define-cmd(1, handle: (..args) => []),
  raisebox: define-cmd(2, handle: (up, it) => box(baseline: -length-of(up), $it$)),
  // (nothing to refer to on a card: as MathJax shows an unknown label)
  ref: define-cmd(1, alias: "#mitexref", handle: (..args) => [???]),
  eqref: define-cmd(1, alias: "#mitexeqref", handle: (..args) => [(???)]),
  // Symbols.
  argmax: define-sym("argmax", sym: math.op("arg\u{2009}max", limits: true)),
  argmin: define-sym("argmin", sym: math.op("arg\u{2009}min", limits: true)),
  // (one character: \\left makes it as tall as what it encloses)
  lVert: define-sym("lVert", sym: math.class("opening", "‖")),
  rVert: define-sym("rVert", sym: math.class("closing", "‖")),
  hline: define-sym("mitexhline", sym: hline-mark),
  dashleftarrow: define-sym("⇠"),
  dashrightarrow: define-sym("⇢"),
  Bbbk: define-sym("𝕜"),
  unicode: define-glob-cmd("{,b}t", "mitexunicode", handle: (..args) => {
    let code = str-of(args.pos().last()).trim()
    if code.starts-with("x") { code = "0" + code }
    if code.match(regex("^(0x[0-9a-fA-F]{1,6}|\d{1,7})$")) == none { [] } else { math.upright(str.from-unicode(eval(code))) }
  }),
  celsius: define-sym("°C"),
  ohm: define-sym("Ω"),
  micro: define-sym("µ"),
  perthousand: define-sym("‰"),
  iiiint: define-sym("integral.quad"),
  hdots: define-sym("dots.h"),
  // Over, under and beside.
  overparen: limits-handle("mitexoverparen", math.overparen),
  wideparen: limits-handle("mitexoverparen", math.overparen),
  underparen: limits-handle("mitexunderparen", math.underparen),
  utilde: define-cmd(1, handle: it => $attach(limits(it), b: tilde.op)$),
  underrightarrow: under-arrow(std.sym.arrow.r),
  underleftarrow: under-arrow(std.sym.arrow.l),
  underleftrightarrow: under-arrow(std.sym.arrow.l.r),
  xcancel: define-cmd(1, handle: math.cancel.with(cross: true)),
  overunderset: define-cmd(3, handle: (over, under, it) => $limits(it)^over_under$),
  prescript: define-cmd(3, handle: (over, under, it) => $attach(it, tl: over, bl: under)$),
  buildrel: ignore-sym,
  // Nothing to see.
  hfill: ignore-sym,
  hfil: ignore-sym,
  strut: ignore-sym,
  displaylimits: ignore-sym,
  allowbreak: ignore-sym,
  hdashline: ignore-sym,
  // Environments. (Typst takes one character as the delimiter.)
  matrix: matrix-env(none),
  pmatrix: matrix-env("("),
  bmatrix: matrix-env("["),
  Bmatrix: matrix-env("{"),
  vmatrix: matrix-env("|"),
  Vmatrix: matrix-env("‖"),
  smallmatrix: define-env(none, kind: "is-matrix", alias: none, handle: matrix.with(size: math.inline, delim: none, column-gap: 0.5em, row-gap: 0.2em)),
  "gather*": define-env(none, kind: "is-math", alias: "aligned"),
  multline: define-env(none, kind: "is-math", alias: "aligned"),
  "multline*": define-env(none, kind: "is-math", alias: "aligned"),
  eqnarray: define-env(none, kind: "is-matrix", alias: "eqnarray", handle: (..args) => {
    let line(row) = $#row.at(0) & #row.slice(1).join()$
    block(math.op(math.display(rows-of(args).map(line).join(linebreak()))))
  }),
  "eqnarray*": define-env(none, kind: "is-matrix", alias: "eqnarray"),
  array: define-env(1, kind: "is-matrix", alias: "mitexarray", handle: array-of),
  subarray: define-env(1, kind: "is-matrix", alias: "mitexsubarray", handle: array-of.with(size: math.inline)),
  atop: define-infix-cmd("mitexatop", handle: (a, b) => math.mat(delim: none, row-gap: 0.2em, (a,), (b,))),
  cases: define-env(none, kind: "is-cases", alias: "mitexcases", handle: cases-of),
  rcases: define-env(none, kind: "is-cases", alias: "rcases", handle: cases-of.with(reverse: true)),
  flalign: define-env(none, kind: "is-math", alias: "aligned"),
  "flalign*": define-env(none, kind: "is-math", alias: "aligned"),
  alignat: define-env(1, kind: "is-math", alias: "alignedat"),
  "alignat*": define-env(1, kind: "is-math", alias: "alignedat"),
  dcases: define-env(none, kind: "is-cases", alias: "dcases", handle: cases-of.with(cell: math.display)),
  // Arrows with text.
  xleftarrow: arrow-handle("xleftarrow", std.sym.arrow.l),
  xrightarrow: arrow-handle("xrightarrow", std.sym.arrow.r),
  xLeftarrow: arrow-handle("xLeftarrow", std.sym.arrow.l.double),
  xRightarrow: arrow-handle("xRightarrow", std.sym.arrow.r.double),
  xleftrightarrow: arrow-handle("xleftrightarrow", std.sym.arrow.l.r),
  xLeftrightarrow: arrow-handle("xLeftrightarrow", std.sym.arrow.l.r.double),
  xhookleftarrow: arrow-handle("xhookleftarrow", std.sym.arrow.l.hook),
  xhookrightarrow: arrow-handle("xhookrightarrow", std.sym.arrow.r.hook),
  xtwoheadleftarrow: arrow-handle("xtwoheadleftarrow", std.sym.arrow.l.twohead),
  xtwoheadrightarrow: arrow-handle("xtwoheadrightarrow", std.sym.arrow.r.twohead),
  xleftharpoonup: arrow-handle("xleftharpoonup", std.sym.harpoon.lt),
  xrightharpoonup: arrow-handle("xrightharpoonup", std.sym.harpoon.rt),
  xleftharpoondown: arrow-handle("xleftharpoondown", std.sym.harpoon.lb),
  xrightharpoondown: arrow-handle("xrightharpoondown", std.sym.harpoon.rb),
  xleftrightharpoons: arrow-handle("xleftrightharpoons", std.sym.harpoons.ltrb),
  xrightleftharpoons: arrow-handle("xrightleftharpoons", std.sym.harpoons.rtlb),
  xtofrom: arrow-handle("xtofrom", std.sym.arrows.rl),
  xmapsto: arrow-handle("xmapsto", std.sym.arrow.r.bar),
  xlongequal: arrow-handle("xlongequal", std.sym.eq),
) + upright-greek.map(name => ("up" + name, define-sym("upright(" + name + ")"))).to-dict())

#let package = (name: "ankinx", spec: (commands: spec), scope: scope)


#import "prelude.typ": *
#import "latex/standard.typ": package as latex-std
#import "extra.typ": package as ankinx

// 1. import all the packages and form a mitex-scope for mitex to use
#let packages = (latex-std, ankinx)
#let mitex-scope = packages.map(pkg => pkg.scope).sum()

// 2. export all packages with specs by metadata and <mitex-packages> label,
//    mitex-cli can fetch them by
//    `typst query --root . ./packages/mitex/specs/mod.typ "<mitex-packages>"`
#metadata(packages) <mitex-packages>

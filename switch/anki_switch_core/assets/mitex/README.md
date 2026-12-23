MiTeX 0.2.7 command definitions (packages/mitex/specs from https://github.com/mitex-rs/mitex,
tag 0.2.7), Apache-2.0 (LICENSE). Used by src/math.rs to evaluate MiTeX's Typst output.

extra.typ (added in mod.typ) and commands.json are AnkiNX's. commands.json is the table of
commands the LaTeX side reads, made from the definitions here: the one built into MiTeX 0.2.7
is of an older version, and names symbols that Typst has renamed since. After a change to
the definitions, make it again and copy it back from the tested tree:
`WRITE_COMMANDS=1 cargo test --lib command_table_is_current`.

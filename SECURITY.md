# Security

The library reads text and compiled programs that may come from other people, so a crash, a hang or an out-of-bounds read
on any input is a security bug.

Report one privately through GitHub's *Report a vulnerability* (the repository's Security tab), with the input that shows
it. Please do not open a public issue first. Only the latest release is supported; fixes go into the next one.

What is in scope: `nodelang::parse`, `format_document`, `analyze`, the NLX compiler, `nlx::verify_structure` and
`nlx::evaluate` on a program that passed it, and the `nodelang` command-line tool. `evaluate` on a program that did not pass
`verify_structure` must still not read outside its arrays. The `fuzz_*` targets (`-DNODELANG_FUZZ=ON`) cover these entry points.

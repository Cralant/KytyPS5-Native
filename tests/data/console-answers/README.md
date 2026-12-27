# Console answers

Rows for `tests/ConsoleAnswerTests.cpp` (target `console_answer_tests`): what a real console returned for a call, with which
arguments, and what it wrote. The test makes the same calls in our libraries.

- `obscene.txt`: from the logs of obSCEne (MIT, `LICENSES/obSCEne-MIT.txt`), PS5 12.40.
- `single-values.txt`: single answers of other consoles, typed in by hand; each names its source.
- `ps5-pro-probe.txt`: answers of a PS5 Pro 11.60 to our own probe.
- `with-switches.txt`: groups of these files once more, with a switch on that is off by default.
- `known-differences.txt`: rows we answer differently today, with the gap and the reason.

The test fails on a difference that is not listed, and on a listed one that is gone. **After a fix, remove the row's line from
`known-differences.txt`**; the test names the file and line.

`KYTY_CONSOLE_ANSWERS_EXTRA` names one more file of rows and `KYTY_CONSOLE_ANSWERS_EXTRA_KNOWN` one more list of known
differences, by absolute path and in the same format, for recordings that can't be part of this repository. Ids must not repeat
those of the files here.

## Rows

    group <name> [NAME=value ...]
    <id> | <NID> <function> | <arguments> | <return> | <outputs> | <source>

    again <name of a group above> <name of this turn> NAME=value ...

`again` runs the group's rows once more with more variables set; their ids are `<id>/<name of this turn>`.

A group runs in a process of its own, with those environment variables set, for at most 10 seconds. Its rows run in order and
can use what earlier ones left. A call that ends the emulator or does not return is that row's answer, and the group is run
again without it. No row may wait for ever, and none may need a second thread.

Arguments, at most six, integers and pointers only:

| Written | Passed |
|---|---|
| `5`, `-1`, `0x80`, `null` | the number |
| `"text"` | the text with its closing zero (`\"`, `\\`, `\x0a`) |
| `in:0a0b`, `u64:5`, `date:2026-10-12T12:34:56.789012` | a buffer holding these bytes, this number, this date record |
| `out:16`, `out:16*a5` | a buffer of 16 bytes, filled with cc or a5 before the call |
| `inout:0a0b` | a buffer that holds this and is compared afterwards |
| `commands:1024`, `commands:1024*ab` | a graphics command buffer object with room for 1024 bytes of commands, filled like `out` |
| `&name`, `&name:16` | the address of 8 (or 16) bytes that are kept for later rows, zero at first |
| `$name`, `$name+0x100` | the 64-bit value kept there, with something added |
| `user`, `callback` | our user id; a function that counts its calls |

Return: a number (32 bits are compared, all 64 with `u64:` in front), `any`, or `arg2`, `arg2+5`: the address of that argument's
buffer (of its commands, for `commands`), plus 5. `-> name` keeps it as `$name`.

Outputs: `<argument, from 0>=<bytes>` for every `out`, `inout` and `commands`. `..` is a byte that is not compared; bytes
behind the listed ones must be as before the call, and nothing may be written behind the buffer. Also `kept` (nothing
written), `any`, `"text"`, and `arg0+4`: that address, in 8 bytes. For `commands` the bytes are all the commands added.

The function `-` with `read32`, `write32`, `copy` (to, from, size) or `callback-calls` is a helper of the test.

## What belongs here

A value seen on a console, with firmware and source, and whether it was a program of its own or a retail title: a program of its
own is refused some things a title may do. Not values that follow a user's settings, unless masked, and not answers on which
two consoles disagree. No tables of projects without a licence.

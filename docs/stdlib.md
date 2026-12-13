# Standard Library Reference

The standard library is written in GLisp and lives in `std/`. It is loaded
automatically at startup unless `--no-stdlib` is given. `std/std.lisp` loads the
modules in this order:

```
core.lisp -> math.lisp -> list.lisp -> strings.lisp -> iter.lisp -> types.lisp -> hash.lisp -> io.lisp
```

All definitions are installed in the global environment. Because `types.lisp`
loads before `io.lisp`, predicates such as `int?` and `file?` are available to
the I/O helpers.

## core.lisp

| Signature | Description |
| :--- | :--- |
| `(setq name value)` | Alias for `set`. |
| `(set! name value)` | Alias for `set`. |
| `(not x)` | `t` when `x` is nil, otherwise `nil`. |
| `(zero? x)` | True when `x = 0`. |
| `(pos? x)` | True when `x > 0`. |
| `(neg? x)` | True when `x < 0`. |
| `(identity x)` | Returns `x`. |
| `(id x)` | Returns `x`. |

### Control macros

`core.lisp` defines the standard control forms as macros. They are available
whenever the standard library is loaded and are not part of the bare runtime
(use `--no-stdlib` to omit them).

| Signature | Description |
| :--- | :--- |
| `(and expr ...)` | Short-circuiting boolean AND; `(and)` is `t`. |
| `(or expr ...)` | Short-circuiting boolean OR; `(or)` is `nil`. |
| `(when test body ...)` | Evaluates the body only when `test` is true. |
| `(unless test body ...)` | Evaluates the body only when `test` is false. |
| `(cond (test body ...) ... (else body ...))` | Multi-branch conditional; a clause with an empty body returns its test value. |
| `(case value (key body ...) ... (else body ...))` | Compares `value` with evaluated keys using `=`; first match wins. |
| `(dotimes (variable count [result]) body ...)` | Loops `variable` from `0` to `count - 1`; `result` sees the final binding. |
| `(incf place [delta])` | Adds `delta` (default `1`) to the variable `place` and returns the new value. |
| `(decf place [delta])` | Subtracts `delta` (default `1`) from the variable `place` and returns the new value. |

## math.lisp

### Constants

| Name | Value |
| :--- | :--- |
| `PI` | 3.141592653589793 |
| `E` | 2.718281828459045 |
| `PHI` | 1.618033988749895 |
| `float=` | Alias for `approx=` |

### General numeric helpers

| Signature | Description |
| :--- | :--- |
| `(1+ x)` | `x + 1` |
| `(1- x)` | `x - 1` |
| `(even? x)` | Integer parity test |
| `(odd? x)` | Integer parity test |
| `(abs x)` | Absolute value |
| `(min x ...)` | Smallest of one or more numbers |
| `(max x ...)` | Largest of one or more numbers |
| `(clamp x low high)` | Clamps `x` to `[low, high]` |
| `(signum x)` | `-1`, `0`, or `1` |
| `(frac? x)` | True for floats with a fractional part; `nil` for non-floats |
| `(natural? x)` | True for non-negative numbers without a fractional part |
| `(approx= a b [rel-tol] [abs-tol])` | Approximate numeric equality (defaults: `1e-7`, `1e-9`) |
| `(trunc x)` | Truncates toward zero and returns a float |
| `(factorial x)` | Factorial of a non-negative integer (recursive) |
| `(gcd a b)` | Greatest common divisor (integer) |
| `(lcm a b)` | Least common multiple (integer) |
| `(hypot x y)` | `sqrt(x^2 + y^2)` with overflow-conscious scaling |
| `(lerp a b t)` | Linear interpolation between `a` and `b` |
| `(rem a b)` | Remainder consistent with truncation toward zero |
| `(mod a b)` | Floored modulo; the result follows the divisor's sign |
| `(deg->rad deg)` | Degrees to radians |
| `(rad->deg rad)` | Radians to degrees |

`std/math.lisp` defines `mod` as a Lisp function using `floor`. The native `%`
builtin uses C remainder semantics, where the sign follows the dividend.

### Powers and roots

| Signature | Description |
| :--- | :--- |
| `(cbrt x)` | Cube root |
| `(expt base power)` | `base` raised to `power`; exact for an integer `base` and non-negative integer `power` |
| `(isqrt n)` | Floored integer square root of a non-negative integer, exact for bignums |

`expt` uses exponentiation by squaring when both arguments are integers and the
power is non-negative, so `(expt 2 100)` is the exact bignum
`1267650600228229401496703205376` rather than a float; `(expt 2 -1)` is `0.5`
and `(expt 0 0)` is an error, matching `pow`. `isqrt` returns the largest
integer whose square is at most `n`, so `(isqrt 15)` is `3`; a negative or float
argument raises an assertion.

`sqrt` and `pow` are native builtins; see [builtins.md](builtins.md#math).

### Trigonometry

| Signature | Description |
| :--- | :--- |
| `(tan x)`, `(cot x)`, `(sec x)`, `(csc x)` | Tangent, cotangent, secant, cosecant |
| `(asin x)`, `(acos x)`, `(atan x)`, `(acot x)` | Inverse trigonometric functions |
| `(asec x)`, `(acsc x)` | Inverse secant and cosecant |

### Hyperbolic functions

| Signature | Description |
| :--- | :--- |
| `(sinh x)`, `(cosh x)`, `(tanh x)` | Hyperbolic functions |
| `(coth x)`, `(sech x)`, `(csch x)` | Reciprocal hyperbolic functions |
| `(asinh x)`, `(acosh x)`, `(atanh x)` | Inverse hyperbolic functions |
| `(acoth x)`, `(asech x)`, `(acsch x)` | Inverse reciprocal hyperbolic functions |

Domain errors are reported with `assert` and abort the current form.

## list.lisp

| Signature | Description |
| :--- | :--- |
| `(list ...)` | Returns its arguments as a list. |
| `(first x)` | `car` |
| `(last x)` | Last element; O(n) |
| `(last-pair lst)` | Last cons cell; an improper list returns its final pair |
| `(caar x)`, `(cadr x)`, `(cdar x)`, `(cddr x)`, `(caddr x)` | Conventional accessor compositions |
| `(reverse lst)` | Reverses a list (iterative) |
| `(append a b)` | Concatenates two lists (recursive) |
| `(member item lst)` | Returns the sublist starting at `item`, or `nil`; compares with `=` |
| `(nthcdr lst count)` | `lst` after its first `count` elements, sharing the remaining cells |
| `(list-tail lst count)` | Same as `nthcdr` |
| `(list-ref lst index)` | Element at `index`; a negative or out-of-range index is an error |
| `(take lst count)` | Returns the first `count` elements as a new list |
| `(drop lst count)` | Returns `lst` without its first `count` elements |
| `(take-while pred lst)` | Longest prefix of `lst` whose elements satisfy `pred` |
| `(drop-while pred lst)` | `lst` without that prefix, sharing the remaining cells |
| `(remove item lst)` | New list without the elements `=` to `item` |
| `(delete item lst)` | Same as `remove`; see the note below |
| `(count item lst)` | Number of elements `=` to `item` |
| `(sum lst)` | Sum of the numbers in `lst`; an empty list gives `0` |
| `(zip a b)` | Pairs lists, arrays, or vectors (including mixed pairs), stopping at the shorter input |
| `(flatten x)` | Returns a flat list of the atoms in `x`, descending into nested lists |
| `(assoc key alist)` | First pair whose car is `key`, or `nil` |
| `(alist-get key alist [default])` | Cdr of that pair, or `default` (or `nil`) |
| `(alist-delete key alist)` | `alist` without the pairs whose car is `key` |

`remove`, `delete` and `count` compare with `=`, exactly like `member`;
`take-while` and `drop-while` take a predicate like `filter`. GLisp calls
receive copies of their collection arguments, so `delete` cannot mutate the
caller's list and behaves like `remove`. `nthcdr` and `list-tail` share the
remaining cells with `lst` and, like `drop`, return `nil` when `count` reaches
past the end.

```lisp
(nthcdr (list 1 2 3 4) 2)        ; => (3 4)
(list-ref (list "a" "b") 1)      ; => "b"
(last-pair (cons 1 2))           ; => (1 . 2)
(remove 2 (list 1 2 3 2))        ; => (1 3)
(count 2 (list 1 2 2 3))         ; => 2
(sum (list 1 2 3))               ; => 6
(take-while odd? (list 1 3 4 5)) ; => (1 3)
(drop-while odd? (list 1 3 4 5)) ; => (4 5)
```

## strings.lisp

| Signature | Description |
| :--- | :--- |
| `(string-index haystack needle)` | First index of `needle`, or `nil`; empty `needle` gives `0` |
| `(string-contains? haystack needle)` | `t` when `needle` occurs in `haystack`, otherwise `nil` |
| `(string-split string separator)` | Pieces between separators; an empty `separator` raises an error |
| `(string-join list separator)` | Elements converted with `to-string`, joined with `separator` |
| `(string-starts-with? string prefix)` | `t` when `string` begins with `prefix` |
| `(string-ends-with? string suffix)` | `t` when `string` ends with `suffix` |
| `(string-repeat string count)` | `string` repeated `count` times; zero or less gives `""` |
| `(string-replace string from to)` | Replaces every occurrence of `from`, left to right and without overlap |
| `(string-count haystack needle)` | Number of non-overlapping `needle` occurrences; `needle` must be non-empty |
| `(string-index-right haystack needle)` | Last index of `needle`, or `nil`; an empty `needle` gives the length |
| `(string-capitalize string)` | Upcases the first character of each word and downcases the rest |
| `(string->list string)` | List of the one-character strings of `string` |
| `(list->string chars)` | Concatenates the strings in `chars`, e.g. `string->list` output |
| `(string->symbol string)` | Symbol named `string`; see the reader restriction below |
| `(symbol->string symbol)` | Name of `symbol` as a string |
| `(string-whitespace? string)` | `t` for a single space, tab, newline or carriage return |
| `(string-trim-left string)` | `string` without leading whitespace |
| `(string-trim-right string)` | `string` without trailing whitespace |
| `(string-trim string)` | `string` without leading or trailing whitespace |
| `(format template arg ...)` | Replaces each `{}` in `template` with the next argument converted by `to-string`; too few arguments raise an error |
| `(string-pad-left string width)` | Right-aligns `string` in `width` characters with spaces |
| `(string-pad-right string width)` | Left-aligns `string` in `width` characters with spaces |
| `(string-lines text)` | Splits `text` into lines, accepts `\r\n`, drops one trailing empty line, and returns `nil` for an empty string |

A trailing separator produces a trailing empty string, and a string without
separators produces a one-element list.

```lisp
(string-index "hello" "ll")      ; => 2
(string-contains? "hello" "z")   ; => nil
(string-split "a::b::c" "::")    ; => ("a" "b" "c")
(string-join (list 1 2 3) "-")   ; => "1-2-3"
(string-trim "  hi  ")           ; => "hi"
(string-replace "a-b-c" "-" "+") ; => "a+b+c"
(format "{} has {} items" "cart" 3) ; => "cart has 3 items"
```

`format` has no escape for a literal `{}`: the template `"{{}}"` with one
argument gives `"{1}"`, because the first `{}` starts at the second character.
Build such text by concatenation instead.

`string-count` scans left to right and resumes after each match, so
`(string-count "aaaa" "aa")` is `2`; an empty separator is an error.
`string-index-right` returns `nil` when the needle is absent, and the length of
the haystack for an empty needle. `string-capitalize` treats a run of ASCII
letters and digits as one word, so `(string-capitalize "a1b")` is `"A1b"`.

`string->symbol` goes through `read`, because the reader is the only primitive
that creates symbols. The text must therefore read as exactly one bare symbol:
`"foo"`, `"set!"` and `"empty?"` work, while `"foo bar"`, `"(foo)"`, `"123"`
and `""` are rejected with an assertion. A symbol named `"nil"` or `"t"` is
created like any other symbol and is distinct from the global `nil` and `t`
bindings. `symbol->string` is the inverse for every accepted name.

## iter.lisp

| Signature | Description |
| :--- | :--- |
| `(to-list coll)` | Converts a collection to a list. |
| `(to-array coll)` | Converts a collection to an array. |
| `(to-vector coll)` | Converts a collection to a vector. |
| `(map f coll)` | Applies `f` to each element, preserving the collection type. |
| `(filter pred coll)` | Keeps elements for which `pred` is true, preserving the collection type. |
| `(reduce f coll init)` | Left fold: `(f (f init x1) x2) ...` |
| `(each f coll)` | Calls `f` for each element; returns `nil`. |
| `(any? pred coll)` | True when at least one element satisfies `pred`. |
| `(all? pred coll)` | True when every element satisfies `pred`. |
| `(sort-by key coll)` | Returns a sorted copy of `coll`, ordered by `(key element)`; equal keys keep their relative order |
| `(range start end [step])` | List of numbers from `start` up to but not including `end`; a step pointing away from `end` gives an empty list |

`map` and `filter` also accept strings, iterating one-character strings: `map`
returns a list, `filter` returns a string. Any other type (hash maps, numbers)
is an error. `reduce`, `each`, `any?`, and `all?` support lists, arrays, and
vectors. List inputs must be proper lists; improper inputs raise an error. `flatten`
treats an improper tail as an atom.

`to-list`, `to-array` and `to-vector` are the collection converters. Because
they accept lists, arrays and vectors, they already cover `list->vector`,
`vector->list`, `array->vector` and `vector->array`; no separate functions are
defined. They do not accept a string, because `apply` only spreads those three
collection types; use `string->list` and `list->string` for strings.

```lisp
(map 1+ [1 2 3])              ; => [2 3 4]
(filter even? '(1 2 3 4))     ; => (2 4)
(reduce + {1 2 3 4} 0)        ; => 10
(any? even? [1 3 5 6])        ; => t
(all? odd? [1 3 5])           ; => t
```

## hash.lisp

| Signature | Description |
| :--- | :--- |
| `(hash-values map)` | List of the values, in no particular order |
| `(hash-each f map)` | Calls `(f key value)` for every entry; returns `nil` |
| `(hash->alist map)` | List of `(key . value)` pairs |
| `(hash-merge &rest maps)` | New map with every entry; later maps win on a shared key |
| `(hash-copy map)` | Shallow copy of `map` |
| `(hash-has-key? map key)` | `t` when `map` has an entry for `key`; alias for `hash-has?` |

Ordering is unspecified for all three, because a hash map has none. `hash->alist`
is the way to sort entries: `(sort-by car (hash->alist map))`.

```lisp
(set m (hash))
(hash-set m "b" 2)
(hash-set m "a" 1)
(sort-by car (hash->alist m))   ; => ((a . 1) (b . 2))
```

## types.lisp

Type predicates over runtime values. `function?` and `type=` follow `typeof`,
so builtins and special forms count as functions.

| Signature | Description |
| :--- | :--- |
| `(typeid? x)` | True when `x` is a typeid. |
| `(instanceof? type x)` | True when `x` has the typeid `type`; `type` must be a typeid. |
| `(int? x)`, `(bignum? x)`, `(float? x)`, `(number? x)` | Numeric predicates; `int?` and `number?` accept bignums. |
| `(string? x)`, `(symbol? x)`, `(nil? x)` | Scalar predicates. |
| `(function? x)` | True for functions, builtins and special forms. |
| `(macro? x)` | True for macro values. |
| `(list? x)`, `(array? x)`, `(vector? x)`, `(hash? x)` | Collection predicates. |
| `(collection? x)` | True for lists, arrays and vectors. |
| `(file? x)` | True for file handles. |
| `(type= a b)` | True when `a` and `b` have the same `typeof`. |
| `(null? x)` | Alias for `nil?`. |

## io.lisp

### Output

| Signature | Description |
| :--- | :--- |
| `(write value [file])` | Writes the textual representation of `value` (default `*stdout*`). |
| `(write-each coll [file])` | Writes every element of `coll`. |
| `(print ...)` | Writes all arguments to `*stdout*` without a newline. |
| `(println ...)` | Writes all arguments to `*stdout*` followed by a newline. |
| `(eprintln ...)` | Writes each argument on its own line. The `e` prefix means "each". |
| `(fprint file ...)` | Writes arguments to `file`. |
| `(fprintln file ...)` | Writes arguments and a newline to `file`. |
| `(feprintln file ...)` | Writes each argument on its own line to `file`. |
| `(print-err ...)` | Writes arguments to `*stderr*`. |
| `(println-err ...)` | Writes arguments and a newline to `*stderr*`. |
| `(eprintln-err ...)` | Writes each argument on its own line to `*stderr*`. |
| `(printf fmt arg ...)` | Replaces each `{}` in `fmt` with the next argument and writes the result to `*stdout*`; returns `nil`. |
| `(fprintf file fmt arg ...)` | Replaces each `{}` in `fmt` with the next argument and writes the result to `file`. |
| `(printf-err fmt arg ...)` | Replaces each `{}` in `fmt` with the next argument and writes the result to `*stderr*`. |

`write` uses `to-string`, which prints strings verbatim without quotes. The
`printf` family builds on `format` (see [Strings](#strings)), so it has no
escape for a literal `{}` either.

### Input

| Signature | Description |
| :--- | :--- |
| `(input [prompt])` | Writes `prompt`, reads a line from `*stdin*`, and returns it (or `nil` at EOF). |

### Files

| Signature | Description |
| :--- | :--- |
| `(closed? file)` | True when `file` is not open. |
| `(file-mode? file mode)` | True when **all** bits of `mode` are set. |
| `(readable? file)` | True when `file` is open and has `file-read`. |
| `(writable? file)` | True when `file` is open and has `file-write` or `file-append`. |
| `(appendable? file)` | True when `file` is open and has `file-append`. |
| `(open-read path)` | Opens `path` with mode `file-read` (`"r"`). |
| `(open-write path)` | Opens `path` with mode `file-write` (`"w"`, truncates). |
| `(open-append path)` | Opens `path` with mode `file-append` (`"a"`). |
| `(open-read-write path)` | Opens `path` with mode `file-read | file-write` (`"r+"`, no truncation). |

### File modes

```lisp
(defconst file-read 1)
(defconst file-write 2)
(defconst file-append 4)
```

Modes are integers and can be combined with `logior` and inspected with
`logand`:

```lisp
(set f (open "data.txt" (logior file-read file-write)))
(file-mode f)       ; => 3
(readable? f)       ; => t
(writable? f)       ; => t
(appendable? f)     ; => nil
(close f)
(readable? f)       ; => nil: the file is no longer open
```

See [builtins.md](builtins.md#io) for the full `open` mode rules.

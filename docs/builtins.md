# Builtin Reference

This reference covers the special forms and native builtins implemented in
`src/runtime/specforms.c` and `src/runtime/builtins.c`. Higher-level functions
and macros written in Lisp are documented in [stdlib.md](stdlib.md).

`when`, `unless`, `cond`, `case`, `and`, `or`, and `dotimes` are macros defined
in `std/core.lisp`; they are not available with `--no-stdlib`.

- Special forms receive unevaluated syntax tree nodes.
- Builtins receive already-evaluated argument values.
- Unless stated otherwise, arguments are evaluated left to right.
- On error a builtin prints a diagnostic and returns `NULL`, aborting the
  current form.

## Special forms

### `if`

```
(if test consequent)
(if test consequent alternate ...)
```

Evaluates `test`; evaluates `consequent` when it is true, otherwise evaluates the
alternate expressions in order. With no alternate the result is `nil`.

```lisp
(if (> 3 2) "yes" "no") ; => "yes"
```

### `while`

```
(while test body ...)
```

Repeats `body` while `test` is true. Returns `nil`.

### `for`

```
(for (variable collection) body ...)
```

Iterates over a list, array, vector, nil, or string. Strings yield
one-character strings. The variable is bound in a fresh lexical frame to a copy
of each element. Returns `nil`.

### `progn`

```
(progn expr ...)
```

Evaluates the expressions in order and returns the last value.

### `let` / `let*`

```
(let ((name init) ...) body ...)
(let* ((name init) ...) body ...)
```

Creates a new lexical frame. `let` evaluates all initializers in the enclosing
scope (parallel binding); `let*` evaluates each initializer with previous
bindings visible. A binding without an initializer is bound to `nil`.

### `set` / `set-global`

```
(set name value)
(set-global name value)
```

`set` updates the nearest existing variable binding, or defines `name` in the
current frame. `set-global` always writes to the global frame. Both return the
assigned value. Constants cannot be modified.

### `defun` / `lambda`

```
(defun name (parameters ...) body ...)
(lambda (parameters ...) body ...)
```

Creates a function. Parameters may be required, `&optional` (with optional
defaults), or `&rest`. `defun` binds the function in the current environment and
returns it; `lambda` returns an anonymous closure without binding it.

```lisp
(defun greet (who &optional (greeting "Hello") &rest extra)
  (list greeting who extra))
```

### `defmacro`

```
(defmacro name (parameters ...) body ...)
```

Defines a macro. Parameters use the same lambda list as `defun`; they are bound
to the unevaluated argument forms converted to runtime data. The macro body must
return a value representing code; it is converted to syntax and evaluated in the
caller's environment. `defmacro` binds the macro in the current environment and
returns it. Macros share the function namespace and are not callable through
`apply`.

### `defvar`

```
(defvar name [value [docstring]])
```

Declares a global variable. If `name` is already bound globally, `defvar` leaves
the existing value untouched and does not evaluate `value`. Otherwise it
evaluates `value` in the current environment (or binds `nil` when `value` is
omitted), stores it in the global frame, and returns it. Constants cannot be
redefined. The optional docstring is currently accepted and ignored.

```lisp
(defvar *limit* 10)
(defvar *limit* 20)     ; *limit* remains 10
(set *limit* 30)
(defvar *limit* 40)     ; still 30
```

Unlike `set`, `defvar` always targets the global frame; unlike `set-global`, it
does not overwrite an existing binding.

### `defconst`

```
(defconst name value [docstring])
(defconstant name value [docstring])   ; alias
```

Defines an immutable global constant. Re-defining an existing constant with an
equal value is allowed. Built-in constants (`t`, `nil`, `else`, typeids,
`*argv*`) are protected.

### `quote`

```
(quote expr)
'expr
```

Returns `expr` as data. Symbols become symbol values; lists become lists.

### `quasiquote` / `unquote` / `unquote-splicing`

```
(quasiquote expr)
`expr
(unquote expr)
,expr
(unquote-splicing expr)
,@expr
```

Builds a runtime value from a template. Everything is treated as data except
`(unquote ...)`, which evaluates its argument, and `(unquote-splicing ...)`,
which evaluates its argument and splices the elements of a list, array, vector,
or `nil` into the surrounding sequence. Nested quasiquotes raise the quoting
depth; `unquote` and `unquote-splicing` at that depth remain data. Using
`unquote` or `unquote-splicing` outside a quasiquote is an error, and so is
splicing a non-sequence.

### `function`

```
(function name)
#'name
```

Returns the callable bound to `name`, using the nearest lexical binding.

### `add-to-list`

```
(add-to-list variable element [append])
```

Adds `element` to the list stored in `variable` if it is not already present
(compared with `=`). By default the element is prepended; a true third argument
appends it to the end. Accepts a quoted symbol as the variable. Returns the
resulting list.

### `pragma`

```
(pragma name argument ...)
```

Dispatches a runtime directive.

| Directive | Arguments | Result |
| :--- | :--- | :--- |
| `gc-allocated` | none | number of live GC values |
| `gc-collect` | none | `nil`; forces a collection |
| `gc-toggle` | optional boolean | new state; toggles or sets automatic GC |
| `gc-enabled?` / `gc-enabled` | none | current automatic GC state |

## Native builtins

### Runtime

| Signature | Description |
| :--- | :--- |
| `(exit [code])` | Terminates the process with `code` (default `0`). |
| `(typeof value)` | Returns the value's typeid. |
| `(copy value)` | Deep-copies mutable collections while preserving shared and cyclic links within the copy; file copies share their handle. |
| `(load path)` | Evaluates a source file relative to the current unit and returns its last value. |
| `(assert condition [message])` | Returns `nil`; aborts the current form with a diagnostic if `condition` is nil. |

A failing `load` prints a diagnostic and aborts the current form instead of
terminating the interpreter.

### Type predicates

Each predicate takes one value and returns `t` or `nil`. They are native
builtins, so they are available even with `--no-stdlib`. `function?` and `type=`
follow `typeof`: builtins and special forms count as functions.

| Signature | Description |
| :--- | :--- |
| `(typeid? value)` | True when `value` is a typeid. |
| `(instanceof? type value)` | True when `value` has the typeid `type`. The first argument must be a typeid; anything else raises an assertion error. |
| `(int? value)`, `(bignum? value)`, `(float? value)`, `(number? value)` | Numeric predicates; `int?` and `number?` accept bignums. |
| `(string? value)`, `(symbol? value)`, `(nil? value)` | Scalar predicates. |
| `(function? value)` | True for functions, builtins, and special forms. |
| `(macro? value)` | True for macro values. |
| `(list? value)`, `(array? value)`, `(vector? value)`, `(hash? value)` | Collection predicates. |
| `(collection? value)` | True for lists, arrays, and vectors. |
| `(file? value)` | True for file handles. |
| `(type= a b)` | True when `a` and `b` have the same `typeof`. |

`null?` is a stdlib alias for `nil?`.

### Arithmetic

| Signature | Description |
| :--- | :--- |
| `(+ ...)` | Sum; `(+)` is `0`. Promotes to float if any argument is a float, and to a bignum when an integer result exceeds 64 bits. |
| `(- x ...)` | Subtraction. With one argument, negation. Promotes like `+`. |
| `(* ...)` | Product; `(*)` is `1`. Promotes to float if any argument is a float, and to a bignum when an integer result exceeds 64 bits. |
| `(/ x ...)` | Left-associative division. Integer division truncates toward zero; a result that exceeds 64 bits becomes a bignum. Division by zero is an error. |
| `(% a b)` | Integer remainder (C semantics; sign follows the dividend). Accepts ints and bignums. |
| `(int x)` | Converts a number to int, truncating toward zero. Returns ints unchanged. Floats outside the integer range, NaN, and bignums that do not fit in 64 bits are errors. |
| `(float x)` | Converts a number to float, including bignums. Returns floats unchanged. |

Integer arithmetic is arbitrary precision. A result that does not fit in 64 bits
becomes a bignum instead of wrapping; bignums print as plain digits, compare
exactly, and report their type as `bignum`.

Finite floats print with a decimal point or an exponent. The non-finite values
print canonically as `inf`, `-inf`, and `nan`.

### Math

All of these return floats.

| Signature | Description |
| :--- | :--- |
| `(sqrt x)` | Square root |
| `(pow x y)` | `x` raised to `y`; `(pow 0 0)` is an error |
| `(fma a b c)` | Fused multiply-add: `a*b + c` |
| `(copysign magnitude sign)` | Magnitude with the sign of `sign` |
| `(exp x)`, `(exp2 x)` | `e^x`, `2^x` |
| `(log x)`, `(log2 x)` | Natural and base-2 logarithm |
| `(floor x)`, `(ceil x)`, `(round x)` | Rounding |
| `(sin x)`, `(cos x)` | Trigonometric functions |
| `(atan2 y x)` | Two-argument arctangent |

### Comparison

| Signature | Description |
| :--- | :--- |
| `(= x y ...)` / `(eq x y ...)` | Chain comparison using structural equality. |
| `(> x y ...)`, `(< x y ...)`, `(>= x y ...)`, `(<= x y ...)` | Chain comparison. |

`=` is deep equality: numbers compare numerically (int/float may be mixed),
symbols and strings by content, and lists/arrays/vectors element-wise.
Functions compare by name (or identity for anonymous functions). A single
argument is always equal to itself.

The ordered comparisons form a total order over every value kind, so `<` and
the mirrored `>` agree and sorting is deterministic. Lists compare
lexicographically, which makes a proper prefix sort before the longer list,
just like arrays and vectors. NaN is the exception: it is unordered, so every
ordered comparison with a NaN is false. `sort` gives it a deterministic place
instead, after every other number.

### Pairs and lists

| Signature | Description |
| :--- | :--- |
| `(car list)` | First element of a non-empty list. |
| `(cdr list)` | Tail of a non-empty list. |
| `(cons a b)` | New cons cell. |
| `(list ...)` | See [stdlib](stdlib.md#listlisp); implemented in Lisp. |
| `(len sequence)` | Length. O(1) for arrays, vectors, strings and maps; O(n) for lists. `nil` has length 0. |
| `(get sequence index)` or `(get index sequence)` | Element access. Also `nth` and `aref`. O(1) for arrays/vectors/strings, O(n) for lists. Strings yield one-character strings. |

### Arrays and vectors

| Signature | Description |
| :--- | :--- |
| `(array ...)` | Builds a fixed array from its arguments. |
| `(vector ...)` | Builds a dynamic vector from its arguments. |
| `(set-at collection index value)` / `(aset ...)` | Replaces an element of an array or vector and returns the new value. |
| `(push vector value ...)` / `(vector-push ...)` | Appends values and returns the vector. |
| `(pop vector)` / `(vector-pop vector)` | Removes and returns the last element; an empty vector is an error. |
| `(sort collection [less?])` | Returns a sorted copy of a list, array or vector. Without `less?` the order is ascending by the language comparison; with it, `(less? a b)` decides whether `a` comes first. Stable, and the source is left unchanged. |

### Hashmaps

Hash maps associate string keys with arbitrary values. Symbols are accepted as
keys and stored by name, so `'name` and `"name"` are the same key.

| Signature | Description |
| :--- | :--- |
| `(hash)` | Returns a new empty map. |
| `(hash-set map key value)` | Inserts or replaces `key` and returns `map`. |
| `(hash-get map key [default])` | Stored value; `default` when missing, else `nil`. |
| `(hash-has? map key)` | `t` when `key` is present, `nil` otherwise. |
| `(hash-delete map key)` | Removes `key`; `t` if it was there, else `nil`. |
| `(hash-keys map)` | List of keys in no particular order. |
| `(len map)` | Number of entries. |

```lisp
(set h (hash))
(hash-set h "name" "glisp")
(hash-get h "name")      ; => "glisp"
(hash-get h "missing" 0) ; => 0
(len h)                  ; => 1
```

Maps print as `#hashmap(N)`, where `N` is the entry count. They compare equal
only to themselves: two separately built maps with the same contents are not
equal.

### Functions

| Signature | Description |
| :--- | :--- |
| `(apply function arg ... collection)` | Calls `function` with the leading arguments followed by the elements of `collection` (list, array, vector, or nil). |
| `(read string)` | Parses the first expression as data, without evaluating it. Trailing text is ignored, empty input reads as `nil`, and a syntax error raises. |
| `(eval data)` | Converts `data` to code and evaluates it in the current environment. Accepts atoms, proper lists, arrays, and vectors; other values raise a type error. |

```lisp
(apply + 1 2 '(3 4)) ; => 10
```

### Strings and printing

| Signature | Description |
| :--- | :--- |
| `(to-string value)` | Returns a string representation. Strings are returned as-is. |
| `(write-string string [file])` | Writes bytes to `file` (default `*stdout*`) and returns the number written. |
| `(string-append string ...)` | Returns a new string with every argument concatenated. |
| `(substring string start [end])` | Returns the bytes in `[start, end)`; `end` defaults to the string length. Raises when the range is out of bounds. |
| `(string-search haystack needle [start])` | First index of `needle` in `haystack` at or after `start` (default `0`), or `nil`. An empty `needle` gives `start`; an out-of-range `start` raises. |
| `(string-upcase string)` | Returns a copy with ASCII letters uppercased. |
| `(string-downcase string)` | Returns a copy with ASCII letters lowercased. |
| `(string->number string)` | Parses the reader's number syntax: an optional `-`, digits, and an optional fractional part. Integer values beyond 64 bits become bignums; returns `nil` for anything else, including overflowing floats. |

### I/O

| Signature | Description |
| :--- | :--- |
| `(open path mode)` | Opens a file. `mode` is a string or an integer bitmask. |
| `(close file)` | Closes a file; returns `t` on success and `nil` for standard streams, already-closed files, or failure. |
| `(open? file)` | True when the file is open. |
| `(eof? file)` | True when the end-of-file indicator is set; closed files are an error. |
| `(file-mode file)` | Returns the mode bitmask. Survives `close`. |
| `(flush [file])` | Flushes buffered output (default `*stdout*`). |
| `(read-line [file])` | Reads one line, strips `\n`/`\r\n`, and returns it; returns `nil` at EOF. |

#### Mode strings

`open` accepts `"r"`, `"w"`, or `"a"`, optionally followed by `"+"` and/or `"b"`
(each at most once, in either order; e.g. `"r+"`, `"w+b"`, `"rb+"`). The lone
`"+"` is shorthand for read/write, like `"r+"`. `w` truncates; `a` appends.

#### Mode bitmask

| Bit | Constant (stdlib) | Meaning |
| :--- | :--- | :--- |
| `1` | `file-read` | Readable |
| `2` | `file-write` | Writable (truncates unless combined with append) |
| `4` | `file-append` | Appends at end of file |

Integer modes are combined with `logior`:

```lisp
(open "log.txt" (logior file-append file-read)) ; "a+"
```

Integer-to-`fopen` mapping: `1 -> "r"`, `2 -> "w"`, `4 -> "a"`,
`3 -> "r+"`, `5 -> "a+"`, `6 -> "a"`, `7 -> "a+"`. Zero, negative values, and
unknown bits are rejected.

### Bitwise operations

| Signature | Description |
| :--- | :--- |
| `(logand a b)` | Bitwise AND |
| `(logior a b)` | Bitwise OR |
| `(logxor a b)` | Bitwise XOR |
| `(lognot a)` | Bitwise NOT |

All bitwise builtins require int arguments.

## Metaprogramming

### `macroexpand-1` / `macroexpand`

```
(macroexpand-1 form)
(macroexpand form)
```

`macroexpand-1` expands the outermost macro call in the runtime value `form`
once and returns the expansion as data; if `form` is not a macro call, it is
returned unchanged. `macroexpand` repeats this until the head is no longer a
macro. Neither evaluates the expansion.

### `gensym`

```
(gensym [text])
```

```
(gensym)
; " #:g<counter>"
(gensym "tmp")
; " #:tmp<counter>"
```

Returns a unique symbol whose name starts with a hidden leading space, so it
cannot collide with symbols written in source. Pass TEXT to include a readable
prefix. The counter increments on every call. Intended for macros that introduce
bindings.

# Metaclasses and code injection (`-fmetaclasses`)

Experimental, requires `-freflection`; `-fmetaclasses` without it is an error. The feature can be
detected with `__has_feature(metaclasses)`. Built on the reflection implementation in
[P2996.md](../P2996.md).

With `-freflection -fmetaclasses`, a class may name a *metaclass* (as in P0707):

```c++
#include <meta>
using namespace std::meta::metaclasses;

class(interface) Shape { double area(); };   // pure virtual, public, virtual dtor
class(ordered) Version { int major, minor; }; // public + defaulted <=>, ==
```

A metaclass is a `consteval void M(std::meta::info proto)`. After the members written
in the class body have been parsed, and before the class is completed, `M(^^C)` is
evaluated. It may inspect the members (`members_of`), change them (`make_public`,
`make_virtual`, `compiler_error`), and add members with
`inject_members(proto, "member declarations as text")`. The injected text is lexed and
parsed as if written at the end of the class body. `inject_members` can also be called
from a `consteval { }` block inside a class.

## Code injection with token sequences (P3294-style)

A token sequence `^^{ ... }` is an `std::meta::info` holding the tokens between the
braces. Inside it, `\(e)` is replaced by the value of the constant expression `e` (an
integer, `bool`, string, or a reflection of a type or named entity, which is spelled
fully qualified), `\id(a, b, ...)` by an identifier concatenated from strings, integers
and reflections (via `identifier_of`), and `\tokens(t)` by another token sequence.
`queue_injection(seq)` adds the declarations to the class being defined, from a
metaclass or from a `consteval { }` block in the class:

```c++
consteval void with_setters(std::meta::info proto) {
  for (std::meta::info m : members_of(proto, access_context::unchecked()))
    if (is_nonstatic_data_member(m))
      queue_injection(^^{
        public:
        void \id("set_", identifier_of(m))(\(type_of(m)) v) { \id(identifier_of(m)) = v; }
      });
}
class(with_setters) Settings { int width; double ratio; };
```

Implementation: the parser rewrites `^^{ ... }` to calls of `std::meta::__ts_make(...)`
(one argument per piece), which build the source text; `queue_injection` hands it to
`inject_members`, which lexes and parses it as members of the class. Because the
sequence is kept as text, the tokens are not checked for syntax until injected, and
`\(r)` for a reflection `r` is limited to entities that have a name.

## Metaclasses provided by `<meta>`

Defined in `std::meta::metaclasses`:

| Metaclass | Effect |
|---|---|
| `interface` | Public pure virtual functions only, no data members, copying deleted, virtual destructor. |
| `value` | All members public, no virtual functions. |
| `ordered` | `value` plus defaulted `operator==` and `operator<=>`. |
| `plain_struct` | Public data, no member functions. |

## Metafunctions for writing a metaclass

All are `consteval` functions in `std::meta`:

| Function | Purpose |
|---|---|
| `inject_members(info cls, string_view code)` | Parse `code` as members at the end of `cls`. |
| `inject_members(info cls, info token_sequence)` | The same, for a token sequence. |
| `make_public`, `make_protected`, `make_private` | Change the access of a member. |
| `make_virtual(info fn)`, `make_virtual(info fn, bool pure)` | Make a member function virtual (optionally pure). |
| `compiler_error(string_view message)` | Emit a diagnostic from the metaclass. |
| `injection_target()` | The class currently being defined, or a null reflection. |
| `queue_injection(info seq)` | Inject a token sequence into the class being defined. |
| `queue_injection_after_class(info seq)` | Inject a token sequence at namespace scope, right after the class (see below). |

## Declarations after the class: `queue_injection_after_class`

`queue_injection_after_class(seq)` queues declarations that are parsed at namespace scope
immediately after the definition of the class being defined, which must be a namespace-scope class.
Use it to emit an out-of-class definition of a static data member:

```c++
consteval void with_counter(std::meta::info proto) {
  std::meta::queue_injection(^^{ public: static int counter; });
  std::meta::queue_injection_after_class(^^{ int \(proto)::counter; });
}
```

Status: this facility has no test in this repository yet; it was validated on a large out-of-tree
code base. A test is the next thing to add.

Why: an inline variable with a dynamic initializer is emitted in every translation unit that imports
the module (Microsoft ABI), together with everything its initializer instantiates. A non-inline
static member is defined once, in the translation unit of the module interface. Replacing
`static inline T member;` with this pattern removed about 200 registrars from every importer in one
large code base and cut the full-build `.cpp` compile time from 12471 s to 3608 s.

Inside an `export` declaration the queued declarations wait for the enclosing declaration, and are
parsed only in the scope that holds the class.

Limitations: metaclasses cannot be applied to class templates; injection targets only
the class being defined (not namespaces or functions); implicit special members are not
yet declared while a metaclass runs.

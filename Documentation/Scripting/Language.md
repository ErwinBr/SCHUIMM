# SCHUIMM Script — language specification (version 4.7)

SCHUIMM Script is a small, statically typed scripting language with Python-inspired syntax,
made for 2D adventure games: readable scripts that call engine functions and wait without
blocking the game. It is **not** Python; see [Differences from Python](#differences-from-python).

This document describes the language as implemented by `schuimmc` and the SCHUIMM runtime.
The language version (4.7) is recorded in every bytecode file and is independent of the bytecode
format version ([Bytecode.md](Bytecode.md)).

Version 4.7 adds the `layer` type: a reference to a non-interactive scenery layer of a room or
interface scene, a kind of `entity` (§3.3, §3.8).

Version 4.6 adds the `image` type: immutable pixels, such as a captured thumbnail (§3.3).

Version 4.5 adds the `room` type: an authored room, named by its id like other authored entities
(§3.3, §3.8).

Version 4.4 adds the `sound` type: a handle to one playback of a recording (§3.3).

Version 4.3 adds authored identifiers: the scripts of a game name its actors, objects, items and
interfaces by their ids (§3.8).

Version 4.2 adds persistent interface handles and behaviours.

Version 4.1 adds item references and item behaviours.

Version 4.0 adds typed arrays (§3.7) and calls to overloaded and variadic native functions (§6.1).

Version 3.0 compiles the scripts of a game into one program: variables, functions, `extern func`
declarations and enums declared in any file can be used in every other file, without imports
(§1). It adds global variables and object variables that keep their values between calls (§7),
default values, `None` for references (§3.6), and `+=`, `-=`, `*=`, `/=`.

Version 2.0 added:
- `var` declarations, which are now required (§7);
- the entity reference types `actor`, `object` and `entity` (§3.3);
- scoped enums (§3.4);
- the vector type `vec2` (§3.5);
- native API interfaces: engine functions and enums a script can use without declaring them
  (§6.1);
- `spawn`, coroutine references, `cancel()` and waiting for engine operations (§9).

Scripts written for 1.x must be updated: add `var` to declarations and recompile them.

```python
# A complete script.
extern func play_chime()

func main():
	print("Welcome to SCHUIMM!")

	var counter = 0
	while counter < 3:
		print(counter)
		counter = counter + 1
		wait(1.0)

	play_chime()
	print("Finished!")
```

More examples: [Examples/](Examples/).

## 1. Source files

* Source files are UTF-8. Invalid UTF-8 is an error. Line endings may be `\n`, `\r\n` or `\r`.
* A file is a sequence of variable declarations (`var`, global variables, §7.2), function
  declarations (`func`), native function declarations (`extern func`), behaviour declarations
  ([§8](#8-behaviours)) and enum declarations (`enum`, [§3.4](#34-enums)).
  There are no statements at the top level.
* **The scripts of a game form one program.** Every variable, function, `extern func` and enum
  declared at the top level of any participating file is visible in all of them. There is no `import`,
  `export` or `global`, and no file of declarations: put a declaration where it belongs, for
  example a function about the kitchen in the kitchen's script.

  ```python
  # Scripts/Global.sch
  func award_points(amount: int):
  	print("Points: " + str(amount))
  ```

  ```python
  # Rooms/Kitchen/Kitchen.sch
  object oven:
  	func use():
  		award_points(10)        # declared in another file
  ```

  * Declarations may be used before or after their place, in the same or another file; the
    order of the files does not matter.
  * A name can be declared once in the whole game. A second declaration is an error naming both
    places, never "the later file wins". Identical `extern func` declarations in several files
    are fine; differing ones are an error.
* Every file has a **role**, given by whatever refers to it (the build):
  * a *global* script holds game-wide declarations only (`var`, `func`, `extern func`, `enum`);
  * a *room* script may also hold the `object` declarations of its room;
  * an *actor* script holds the declarations of an actor's script.
  A file compiled on its own (`schuimmc file.sch`) is a room script.
* Diagnostics give `file:line:column`; lines and columns are 1-based and columns count bytes
  (a tab is one column).

## 2. Lexical structure

### 2.1 Lines and indentation

* A *logical line* ends at a line break, except inside parentheses, where line breaks are
  ignored (implicit line joining). There is no backslash continuation and no `;`.
* Blocks are delimited by indentation. **A tab is one indentation level, and only tabs may
  indent.** The leading whitespace of a line must consist of tabs only:
  * spaces in leading whitespace are an error ("Indentation must use tabs, not spaces"), and so
    is a mix of tabs and spaces ("Inconsistent indentation");
  * a line may be at most one level deeper than the previous line;
  * a line ending with `:` must be followed by a line one level deeper ("Expected an indented
    block"); a deeper line anywhere else is "Unexpected indentation";
  * a line may dedent any number of levels.
* Blank lines and lines containing only a comment do not affect indentation, whatever their
  leading whitespace.
* Continuation lines inside parentheses or square brackets may start with tabs and spaces freely.
* A tab anywhere else (between tokens) is an error. Tabs inside string literals and comments are
  allowed.
* The lexer turns indentation into `INDENT` and `DEDENT` tokens and ends every logical line with
  `NEWLINE`. At the end of the file it closes all open blocks.

### 2.2 Comments

`#` starts a comment that runs to the end of the line (outside string literals).

### 2.3 Identifiers and keywords

* Identifiers: `[A-Za-z_][A-Za-z0-9_]*` (ASCII only). Use `snake_case` by convention.
* Keywords: `func extern object enum var self if elif else while for in return pass and or not
  True False None spawn`.
* Reserved names (not keywords, but they cannot be redefined or used as variable or function
  names): the type names `int float bool string vec2 entity actor coroutine operation`, the
  conversion functions `int float str`, the constructor `vec2`, and `range`. Array operation
  names (§3.7), `array`, `item` and `interface` are also reserved as function names.
* The functions and enums of the native interfaces the script is compiled with (§6.1), such as
  `print`, `wait` and `length`, cannot be redeclared either.
* `true`, `false`, `none` are ordinary (undefined) names; the compiler suggests `True`, `False`
  or `None`.

### 2.4 Literals

| Literal | Syntax | Type |
|---|---|---|
| Integer | decimal digits, e.g. `0`, `42`, `9223372036854775807`; no leading zeros, no `_`, no hex | `int` |
| Float | digits `.` digits, optionally with exponent: `3.5`, `0.25`, `1e3`, `2.5E-2`. A digit is required on both sides of `.` (`1.` and `.5` are errors) | `float` |
| String | `'...'` or `"..."` on one line | `string` |
| Boolean | `True`, `False` | `bool` |
| None | `None` | `None` (see §3) |
| Array | `[1, 2, 3]`, `[]` | `array[T]` (§3.7) |

* An integer literal must fit in `int`. The single exception is `-9223372036854775808`, accepted
  because the minus sign is part of the literal there.
* A float literal that overflows to infinity is an error.
* String escapes: `\n \t \r \0 \\ \' \"` and `\xHH` with `HH` ≤ `7F` (ASCII). Any other escape is an
  error. Non-ASCII text is written directly (UTF-8). There are no triple-quoted, raw or f-strings.

### 2.5 Operators and punctuation

`+ - * / // % == != < <= > >= = += -= *= /= ( ) [ ] , : -> .` and the keyword operators
`and or not in`.

## 3. Types

| Type | Values |
|---|---|
| `int` | signed 64-bit integers, −2⁶³ … 2⁶³−1 |
| `float` | IEEE 754 binary64 (including ±infinity and NaN, which can arise from arithmetic) |
| `bool` | `True`, `False` |
| `string` | immutable UTF-8 text |
| `vec2` | a 2D vector of two `float` components, `x` and `y` (§3.5) |
| `actor` | a reference to an actor (§3.3) |
| `object` | a reference to a room object, e.g. `self` in a handler (§3.3, [§8.4](#85-self)) |
| `item` | a reference to a persistent inventory item (§3.3) |
| `interface` | a reference to a persistent interface scene (§3.3) |
| `layer` | a reference to a scenery layer of a room or interface scene (§3.3) |
| `entity` | a reference to an actor, a room or interface object, an item or a scenery layer (§3.3) |
| enum types | the members of a scoped enum, e.g. `Direction.NORTH` (§3.4) |
| `coroutine` | a reference to one running invocation, made by `spawn` (§9.2) |
| `operation` | a reference to one engine operation, e.g. an animation playback, returned by engine functions (§9.4) |
| `array[T]` | a mutable sequence of values of a single element type `T` (§3.7) |
| `None` | the "no value" type: the result of a function without a return type |

`None` is also the return type of functions declared without `->`; a call of such a function has
no value and can only be used as a statement. As a value, `None` is the *null* handle of the
types `actor`, `object`, `item`, `layer`, `interface`, `entity`, `coroutine` and `operation` (§3.6).

### 3.1 Type inference and annotations

* A variable declared without a type gets the type of its initialising expression:
  `var size = 100` is `int`, `var speed = 3.5` is `float`, `var has_key = True` is `bool`,
  `var name = "Alex"` is `string`, `var spot = vec2(10, 20)` is `vec2`.
* An annotation states the type explicitly: `var size: float = 100`. The initialiser must be
  assignable to it (§3.2). A declaration without an initialiser is an error.
* Parameter types are mandatory: `func f(amount: int, scale: float)`.
* The return type follows `->`; without it the function returns `None`.

### 3.2 Conversions

There are two implicit conversions, both widening: **int → float**, and **actor**, **object**,
**item** and **layer → entity** (§3.3). They apply where the wider type is expected and the narrower one is
given: assignment, arguments and `return`. There is no implicit narrowing.

Int → float also applies to operands. It applies where a `float` is expected and an `int` is
given:

* assignment to a `float` variable, argument for a `float` parameter, value of `return` in a
  function returning `float`;
* the `int` operand of an arithmetic or comparison operator whose other operand is `float`;
* both operands of `/`.

Integers beyond 2⁵³ may lose precision in this conversion (round to nearest).

Every other conversion is explicit:

| Call | Accepts | Result |
|---|---|---|
| `int(x)` | `int` (unchanged), `float` (truncates toward zero), `bool` (`True` → 1, `False` → 0) | `int` |
| `float(x)` | `int`, `float` | `float` |
| `str(x)` | `int`, `float`, `bool`, `string` | `string` (text as in §6.3) |

`int(x)` of a NaN, an infinity or a float outside the `int` range is a runtime error.
There is no conversion to `bool` and no truthiness: conditions must be `bool`. References, enums
and vectors have no conversions to other types.

### 3.3 Entity references

Scripts refer to actors, room objects and items through references, which the engine hands out: `self`
in a handler, or the result of an engine function. A script cannot make a reference up.

| Type | Refers to |
|---|---|
| `actor` | an actor |
| `object` | a room or interface object |
| `item` | an inventory item instance |
| `layer` | a scenery layer of a room or interface scene: artwork that is never interactive |
| `entity` | an actor, a room or interface object, an item, or a scenery layer |

`get_entity_at(position)` picks in room coordinates. `get_entity_at_screen(position)` and
`get_mouse_over()` pick across visible interface scenes and the active room. Button handlers
receive the captured entity in their third parameter. Use `is_valid(target)` to check
whether a reference still names a live entity. [Global input handlers](../Architecture/Adventure.md#global-input-handlers)

* `actor`, `object`, `item` and `layer` widen implicitly to `entity`. To obtain a concrete live
  reference, use `as_actor(e)`, `as_object(e)`, `as_item(e)` or `as_layer(e)`. A different entity kind, an
  expired reference or a null argument produces a typed null.
* References can be stored in variables, passed, returned and compared with `==` and `!=`
  (§4.3). They have no other operators or members.
* A reference only names an entity. The entity's state belongs to the engine and is read and
  changed through engine functions. A reference to an entity that no longer exists does not move
  to another entity: an engine function given it reports an error.
* A `layer` can be moved, shown, hidden, paused and animated through the entity functions, but it
  is never interactive: picking never returns one, and functions about names, speech,
  interaction or approach stop the script with an error when given a layer.
  [Scenery layers](../Architecture/Rooms.md#scenery-layers)

A `sound` handle refers to one playback of a recording (`play_sound`). It is nullable, can be
compared with `==` and `!=` and waited for with `wait(sound)`. A playback that ended keeps its
handle, which then reports a terminal playback; a handle never refers to a newer playback.
[Sounds](../Architecture/Adventure.md#sounds)

A `room` refers to one of the game's rooms as authored: its definition, not a live instance. It
is valid whether or not the room is entered, so `kitchen` is the same room before, during and
after a visit. It is nullable (`get_room("nowhere")` is `None`), can be compared with `==` and
`!=`, and stored in variables. A room reference belongs to its game session: after a restart
the old reference names nothing. [Rooms](../Architecture/Adventure.md#rooms)

An `image` refers to immutable pixels (RGBA), made by engine functions; a script cannot make
one up. It is nullable, can be stored in variables, arrays and globals, passed, returned and
compared with `==` and `!=`. Two image values are equal when they are the same image, not when
their pixels happen to match: every capture is a new image, and copying an image value shares
it. An image is never changed, so it can be shown in several places at once. Its size is read
with `get_image_width(i)`, `get_image_height(i)` and `get_image_size(i)` (a `vec2` in pixels); a
`None` image is an error for these. An image lives as long as anything uses it: a variable, an
array, or an object showing it. `print` shows `image(320x180)`. In a game,
`capture_thumbnail()` makes one from the screen ([Thumbnails](../Architecture/Adventure.md#thumbnails)):

```python
var preview: image

func remember_screen():
	preview = capture_thumbnail()
	print(get_image_size(preview))
	set_image(preview_object, preview)
```

`set_image(object, picture)` shows it on a room or interface object
([Dynamic images](../Architecture/Adventure.md#dynamic-images)).

An `interface` handle refers to the scene container. It can be compared to another
`interface` or `None`. Its objects use `object` references, which widen to `entity`.
[Interface natives](../Architecture/Adventure.md#interface-lifecycle)

Game sessions can use the engine enums `MouseButton` and `Key` in conventional
[global input handlers](../Architecture/Adventure.md#global-input-handlers).

### 3.4 Enums

```python
enum Light:
	RED
	YELLOW
	GREEN

func next(light: Light) -> Light:
	if light == Light.RED:
		return Light.GREEN
	return Light.RED
```

* `enum Name:` declares a scoped enum at the top level, followed by an indented list of member
  names, one per line. An enum has at least one member; member names are unique within it.
* Members are always written with the enum's name: `Light.RED`. There are no unqualified
  members.
* An enum is a type of its own. Its values compare with `==` and `!=` to values of the same enum
  only. They have no order, no arithmetic and no conversion to or from `int`.
* Enums may be used before their declaration. Their names share the top-level namespace with
  functions, natives and objects.
* Native interfaces can declare enums too (engine enums, §6.1), for example `Direction` or
  `Easing` of the adventure API. Scripts use them like their own enums but cannot redeclare them. The engine
  checks an engine enum's identity (its interface, name and members) when the script is loaded,
  so its members always mean the same thing.

### 3.5 vec2

`vec2` is a value type of two `float` components:

```python
var start = vec2(100, 240)        # ints widen to float
var step = vec2(2.5, 0) * 4
var target = start + step
target.y = target.y - 10
print(target)                     # vec2(110.0, 230.0)
print(distance(start, target))
```

* `vec2(x, y)` makes a vector; both arguments are numbers (ints widen).
* `v.x` and `v.y` read the components (type `float`). `v.x = expression` sets a component of a
  `vec2` variable.
* Vectors are values: assigning or passing one copies it, so changing a copy never changes the
  original.
* Operators:

  | Expression | Result |
  |---|---|
  | `a + b`, `a - b` | componentwise, both `vec2` |
  | `v * s`, `s * v`, `v / s` | each component times / divided by the number `s` |
  | `-v` | both components negated |
  | `a == b`, `a != b` | componentwise float equality |

  `v / 0` is the float division-by-zero error. Other results follow float arithmetic (they may
  be infinite or NaN). There is no `v * v`, `v // s` or ordering.
* The core interface provides `length(v)`, `distance(a, b)`, `normalize(v)` and
  `lerp(a, b, t)` (§6.2).

### 3.6 None, the null handle

`None` is a value of the handle types `actor`, `object`, `entity`, `coroutine` and `operation`: "no
entity", "no coroutine", "no operation". A variable of such a type declared without a value
holds it (§7.4).

```python
var guard: actor = None
func remember(someone: actor):
	if guard == None:
		guard = someone
```

* `None` can be assigned to, passed for and returned as any handle type. Its type cannot be
  inferred: `var x = None` is an error; write the type.
* References compare with `None` (`guard == None`, `None != target`); all null references are
  equal. Coroutines and operations are not compared, also not with `None`.
* An engine function given `None` reports an error, as for a reference to an entity that no
  longer exists. `cancel(None)` does nothing.

### 3.7 Arrays

An `array[T]` holds values of one element type. Elements may be numbers, booleans, strings,
vectors, enum members, or actor, object, item, interface, entity, coroutine and operation references. A literal
takes its type from the surrounding context when a specific array type is expected. Otherwise,
the compiler infers a common element type. Empty literals and literals containing only `None`
need a type from context. For example, `var names: array[string] = []` declares an empty array
and `[1, 2.5]` infers `array[float]`. Element expressions use the usual implicit conversions.
An existing array's type is fixed. For example, an `array[int]` cannot be assigned to
`array[float]` and an `array[actor]` cannot be assigned to `array[entity]`.

Assignment, argument passing and return share the same mutable storage. Use `copy(values)`
for an independent array with the same elements. The copy keeps the same entity and operation
handles. Each declaration without an initializer and each evaluation of a literal creates fresh
storage.

| Operation | Effect |
|---|---|
| `values[i]` | Read the element at zero-based integer index `i`. |
| `values[i] = value` | Replace the element at index `i`. |
| `len(values)` | Return the number of elements. |
| `append(values, value)` | Add an element at the end. |
| `insert(values, i, value)` | Insert before index `i`. The index may also be the length, to append. |
| `remove_at(values, i)` | Remove the element at index `i`, shifting later elements left. |
| `clear(values)` | Remove all elements. |
| `copy(values)` | Return a shallow copy with independent storage. |
| `value in values` | Check whether any element equals the value after conversion to the element type. |

A negative index or an index outside the operation's bounds raises a runtime error. Array
mutation functions return no value. Direct iteration uses a snapshot (§5.2).

### 3.8 Authored identifiers

In a game, every entity that a resource declares has an id, and the scripts can use that id as
a name. The game build ([Adventure.md](../Architecture/Adventure.md#the-game-build)) declares
one **authored identifier** for each room, actor placement, room object, scenery layer, interface
scene, interface object, interface layer and inventory item, with its type:

| Declared in | Example | Type |
|---|---|---|
| the game's `rooms` (each room resource's `id`) | `kitchen` | `room` |
| a room's `actors` | `hero` | `actor` |
| a room's `objects` | `radio` | `object` |
| an interface's `objects` | `close_button` | `object` |
| a room's or an interface's `layers` | `sky` | `layer` |
| the game's `items` | `brass_key` | `item` |
| the game's `interfaces` | `inventory` | `interface` |

```python
func open_radio():
	walk_to(hero, vec2(400, 200))
	set_visible(radio, False)
	add_inventory(brass_key)
	set_visible(inventory, True)
```

**An identifier names the entity that has the id now.** Reading `cook` looks for the cook in the
active room every time. Outside a room with a cook, `cook` is `None`. When the player enters a
room with the cook, `cook` names that room's cook:

```python
if is_valid(cook):
	say(cook, "Hello.")
```

**A captured reference keeps naming one instance.** A variable that stores the value of an
identifier holds a reference (§3.3). When that entity is destroyed (its room is left), the
reference becomes invalid. It does not move to the cook of the next room:

```python
var first_cook: actor = cook   # This cook, in this room.
# ... after the room was left and entered again:
print(first_cook == cook)      # False: cook is the new cook, first_cook names the old one.
```

Items and interfaces exist for the whole game session, so their identifiers always name the same
entity.

Rules:

* Authored identifiers are read-only: `hero = None` is an error. To keep a reference, store it in
  a variable.
* Every id is unique in the game, whatever kind of entity has it. Two rooms cannot both have a
  `door`: name them `kitchen_door` and `hall_door`. The only exception is a **recurring actor**:
  placements of the same actor resource with the same id in several rooms (the hero in every
  room) are one identity. The build reports two entities with one id, naming both resources.
* A global variable, function or enum with the name of an authored identifier is an error. A
  local variable, parameter or instance variable may reuse the name, with a shadowing warning
  (§7.5); inside its scope the name means the variable.
* An id must be a valid identifier (§2.3) that is not a keyword or built-in name.
* `get_actor("hero")`, `get_object("radio")`, `get_item("brass_key")` and
  `get_interface("inventory")` still look entities up by a computed id.
* A script compiled on its own (`schuimmc file.sch`) has no authored identifiers.

## 4. Expressions

### 4.1 Precedence and associativity

From lowest to highest:

| Level | Operators | Associativity |
|---|---|---|
| 1 | `or` | left |
| 2 | `and` | left |
| 3 | `not` (prefix) | — |
| 4 | `== != < <= > >= in` | **non-associative**: `a < b < c` is a syntax error |
| 5 | `+ -` | left |
| 6 | `* / // %` | left |
| 7 | `-` (prefix negation) | — |
| 8 | call `f(...)`, member `.name`, index `[i]`, parentheses | left |

So `-a * b` is `(-a) * b`, `-v.x` is `-(v.x)`, `not a == b` is `not (a == b)`, and
`a or b and c` is `a or (b and c)`. Only named functions can be called (`f(x)`, not `f(x)(y)`),
and values have no methods (`v.length()` is an error; write `length(v)`).

### 4.2 Arithmetic

| Operator | Operands | Result |
|---|---|---|
| `+ - *` | `int, int` | `int`, checked |
| `+ - *` | numeric, at least one `float` | `float` |
| `/` | numeric | always `float` (true division) |
| `//` | `int, int` | `int`, floored division (rounds toward −∞), checked |
| `//` | numeric, at least one `float` | `float`, floored |
| `%` | `int, int` | `int`; the result has the sign of the divisor: `a == (a // b) * b + a % b` |
| `%` | numeric, at least one `float` | `float`, same rule |
| `-x` | `int` / `float` / `vec2` | same type; `int` negation is checked |
| `+` | `string, string` | concatenation |
| `+ -` | `vec2, vec2` | `vec2` (§3.5) |
| `*` | `vec2` and a number, either order | `vec2` |
| `/` | `vec2, number` | `vec2` |

**Integer overflow** — any `int` result outside −2⁶³ … 2⁶³−1 (including `-(-2⁶³)` and
`-2⁶³ // -1`) — is a **runtime error** ("Integer overflow"). Integers never wrap around.

**Division by zero** — `//`, `%` with an `int` divisor of 0 and `/`, `//`, `%` with a divisor of
0 or 0.0 — is a runtime error, for `int` and `float` alike.

Other `float` operations follow IEEE 754 (overflow gives ±infinity; `inf - inf` gives NaN).

### 4.3 Comparisons

* `==` and `!=` compare two values of the same type, or an `int` with a `float` (the `int` is
  widened). `bool`, `string`, `vec2` and each enum compare only with their own type. `None`,
  `coroutine` and `operation` values cannot be compared.
* References (§3.3) compare with references: two references are equal when they refer to the
  same entity. An `entity` compares with an `actor`, an `object` or an `entity`. Comparing an
  `actor` with an `object` is an error, since they can never be the same entity.
* `< <= > >=` compare numbers (with widening) or two strings. Strings compare byte-wise by their
  UTF-8 encoding (which equals code point order). Booleans, references, enums and vectors are not
  ordered.
* Floats compare by IEEE rules: NaN is unequal to everything, including itself.
* The result is `bool`.

### 4.4 Logical operators

`and`, `or` and `not` take `bool` operands only and produce `bool`. `and` and `or`
**short-circuit**: the right operand is evaluated only if the left does not decide the result.

### 4.5 String concatenation

`+` joins two strings. A string and a number cannot be added; convert with `str(...)`:
`"Score: " + str(score)`. A string created at run time may be at most 16 MiB (runtime error
"String too long" otherwise).

### 4.6 Evaluation order

Expressions are evaluated **left to right**: both operands of a binary operator (left first),
and call arguments in order, before the call. Short-circuiting (§4.4) is the only exception.
Evaluating an expression cannot change a variable (assignment is a statement).

## 5. Statements

```text
statement := assignment | call | if | while | for | return | pass
```

| Statement | Form |
|---|---|
| Declaration | `var name = expression` or `var name: type = expression` (§7) |
| Assignment | `name = expression`; `name.x = expression` or `name.y = …` for a `vec2` variable, or `array[index] = expression` |
| Compound assignment | `name += expression`, `-=`, `*=`, `/=` (also `name.x += …`): `name = name + (expression)` |
| Call | `function(arguments)` — the only expression allowed as a statement |
| Conditional | `if c:` block, any number of `elif c:` blocks, optional `else:` block |
| Loop | `while c:` block |
| Counting loop | `for name in range(...):` block |
| Array loop | `for value in array_expression:` block |
| Return | `return` or `return expression` |
| Empty | `pass` |

A statement that is just an expression other than a call (`x == 1`, `a + b`) is an error,
since it would have no effect.

### 5.1 Conditions

The condition of `if`, `elif` and `while` must be of type `bool`.

### 5.2 The for loop (iteration model)

`for value in values` evaluates the array expression once and takes a shallow snapshot
before entering the loop. The loop variable is local to the body and has the array's element
type. Changes to the original array during the loop do not affect the sequence of values
visited. Use `for i in range(len(values))` for index-based access to the live array. That
form captures the initial length, so shrinking the array can make a later index invalid.

`range` provides the integer counting forms:

| Form | Values |
|---|---|
| `range(end)` | `0, 1, …, end − 1` |
| `range(start, end)` | `start, start + 1, …, end − 1` |
| `range(start, end, step)` | `start, start + step, …` while `< end` (step > 0) or `> end` (step < 0) |

* All arguments are `int`. They are evaluated **once, left to right, before the first
  iteration**; changing a variable used as a bound inside the body has no effect.
* `step` 0 is a runtime error. An empty range runs the body zero times.
* The loop variable is a new `int` variable, visible only in the body. Assigning to it inside
  the body does not change the iteration: the next iteration starts from the hidden counter.
* The hidden counter cannot overflow: `range(m - 3, m, 2)` with `m` the largest `int` works.
* There is no `break` or `continue` (see Limitations); leave a loop early with `return` or a
  condition.

## 6. Functions

```python
func calculate_damage(amount: int, multiplier: float) -> float:
	return amount * multiplier
```

* Functions are declared at the top level and may be called before their declaration and
  recursively. Names must be unique among functions, natives and reserved names.
* Arguments are passed **by value** (strings are immutable, so no copy is observable); the number
  and types of arguments must match the parameters (with int → float widening).
* `return expression` returns a value; in a function with a return type, every path must end
  with a `return` (or an endless `while True:` loop) — the compiler checks this.
  A function without a return type may use `return` without a value (or `return None`); at the
  end of its body it returns automatically.
* Recursion depth is limited (default 200 nested calls); exceeding it is a runtime error.

### 6.1 Native (engine) functions

Engine functions are implemented in C++ by the game. A script sees them in two ways.

**Native interfaces.** The engine declares groups of functions, with their enums, as *native
interfaces*. Their functions and enums can be used without any declaration:
- the **core interface** is available to every script (§6.2);
- further interfaces are given to the compiler for the scripts that need them, for example the
  adventure API for room scripts (`schuimmc --interface adventure`). The build passes them
  automatically for the scripts of a game.

The compiler and the engine use the same declaration of each interface, so their signatures
always agree. A script cannot redeclare an interface function or enum, with `func`, `extern func`,
`object` or `enum`.

A native interface may offer several signatures under the same name. The compiler chooses
the best match based on argument types. Exact matches outrank implicit conversions, which
outrank an `any` parameter or a variadic argument. If no signature is best across the
arguments, the call is ambiguous and fails to compile. When matches are otherwise equal, a
fixed-arity signature wins over a variadic one.

A variadic native declares typed leading parameters and accepts zero or more trailing
arguments. Each trailing argument keeps its own type. A bare `None` has no concrete type in
that position. Pass a variable of a nullable type to supply a null reference.

**`extern func`.** A script may also declare an engine function that no interface provides:

```python
extern func play_sound(name: string, volume: float)
extern func player_health() -> int
```

An `extern func` declaration gives one fixed signature for all calls to that name.

**Loading.** When the bytecode is loaded, every *called* native is looked up by name in the
engine's registry by its resolved signature. A variadic call matches the registered fixed
prefix and carries the types of its trailing arguments in bytecode. Every engine enum the script uses must
exist in the engine with the same members. Otherwise loading fails
([Runtime.md](Runtime.md#native-functions)).

### 6.2 Built-in functions

Always available without declaration. `int`, `float`, `str` and `vec2` are built into the
language; the others are the core interface:

| Function | Meaning |
|---|---|
| `print(value)` | Writes the text of any value (not `None`) to the script output (the engine log and, in the demo, the on-screen console). |
| `wait(seconds: float)` | Suspends the current coroutine for `seconds` of game time. `wait(0)` resumes at the next update. Negative, NaN, infinite or > 10⁹ s is a runtime error. |
| `yield()` | Suspends the current coroutine until the next scheduler update (normally the next frame). |
| `wait(op: operation)` | Suspends the current coroutine until the engine operation `op` completes (§9.4). |
| `cancel(task: coroutine)` | Stops a coroutine (§9.3). |
| `length(v: vec2) -> float` | The length of `v`. |
| `distance(a: vec2, b: vec2) -> float` | `length(b - a)`. |
| `normalize(v: vec2) -> vec2` | `v` scaled to length 1; `vec2(0, 0)` if `v` has length 0 or a non-finite length (never NaN). |
| `lerp(a: vec2, b: vec2, t: float) -> vec2` | `a + (b - a) * t`; `t` is not clamped. |
| `get_image_width(i: image) -> int`, `get_image_height(i: image) -> int` | The size of an image in pixels; a `None` image is a runtime error. |
| `get_image_size(i: image) -> vec2` | `vec2(width, height)` of an image. |
| `int(x)`, `float(x)`, `str(x)` | Conversions (§3.2). |
| `vec2(x, y)` | A vector (§3.5). |

### 6.3 Text of values

`print` and `str` produce:
- integers in decimal (`-42`);
- floats as the shortest decimal that reads back to the same value, always with `.` or an
  exponent, independent of the system locale. Decimal exponents from −4 to 15 are written
  positionally, others with an exponent: `1.0`, `10.0`, `0.1`, `2.5e-07`, `1e+20`, `inf`,
  `-inf`, `nan`, `-0.0`;
- booleans as `True`/`False`;
- strings unchanged.

Only `print` accepts these:
- vectors as `vec2(1.0, 2.5)`;
- enum values as `Light.RED`;
- references as `actor#` or `object#` followed by the engine id (`object#7`);
- coroutine references as `coroutine#` and an internal id, operations by their state
  (`operation(pending)`, `operation(completed)`);
- arrays as bracketed, comma-separated elements, using the same formatting for each element.

`str()` does not accept them.

## 7. Variables and scope

A variable is **declared with `var`** and has a type that never changes. There are three kinds,
by where the declaration is:

| Declared | Kind | Exists | Visible in |
|---|---|---|---|
| inside a function (also parameters) | local | for one call | the rest of its block |
| at the top level of any file | global | once per game session | every function and handler of every file |
| in an `object` declaration | instance | once per object, per room instance | the handlers of that declaration |

```python
var score: int = 0                    # global: the whole game shares it

object oven:
	var inspections: int = 0          # instance: this oven's own
	func look_at():
		var message = "An old oven."  # local: this call's own
		inspections += 1
		score += 1
		print(message)
```

### 7.1 Local variables

* `var x = 1` or `var x: float = 1`; `var x: int` holds the default value (§7.4).
* `x = expression` without `var` assigns an existing variable. Assigning a name that is not
  declared is an error ("Undefined variable 'x'"), with a hint to declare it with `var`.
  Assignment never creates a variable.
* Scopes are **lexical and block-based**: a local declared in a block (function body, `if`
  branch, loop body) is visible from its declaration to the end of that block, including nested
  blocks. It is *not* visible after the block.
* A local cannot be declared twice in a block, and cannot reuse the name of a local, loop
  variable or parameter that is still visible (an error). Sibling blocks and different functions
  may reuse names.
* Each call has its own locals; coroutines never share them.

### 7.2 Global variables

* Every top-level `var` of any file is a **global variable**: there is exactly one of it for the
  whole game session, whichever file declares it — a game-wide script, a room's or an actor's.
* Every function and handler of every file can read and assign it by name. Entering a room or
  creating an actor never makes another copy of it, and destroying a room or an actor does not
  reset it: its value lasts as long as the game session. A new game session starts with every
  global at its initial value.
* A global variable cannot share its name with another global variable, a function, a native or
  an enum, in any file.

### 7.3 Instance variables

* A `var` inside an `object` declaration (§8) is an **instance variable** of that object: each
  object of each instance of the room has its own, starting at the initial value when the room
  instance is created and gone when it is destroyed. Re-entering a room starts its objects'
  variables afresh; keep what must last in a global variable.
* Only the handlers of the same declaration use it. There is no way to reach another object's
  variables (`door.locked` is an error): ask the object's handlers, or use a global.
* All coroutines running for the same object share its variables.

### 7.4 Initial and default values

* A global or instance variable is initialised **once**, before anything runs: when the game
  session (globals) or the instance (instance variables) is created. Its value must be a
  **constant**: a literal (`1`, `2.5`, `"text"`, `True`), a negative number, an enum member
  (`Verb.LOOK`), `vec2(x, y)` with numbers, `None`, or an array literal of such constants.
  Anything else — a calculation, a
  variable, a function call — is an error; compute it in a handler instead, for example the
  room's `init()`. There is no code at the top level, so initialisation never depends on the
  order of files.
* A variable of any kind declared without a value holds the **default value** of its type:

  | Type | Default |
  |---|---|
  | `int` | `0` |
  | `float` | `0.0` |
  | `bool` | `False` |
  | `string` | `""` |
  | `vec2` | `vec2(0, 0)` |
  | an enum | its first member |
  | `array[T]` | a new empty array |
  | `actor`, `object`, `item`, `interface`, `entity`, `coroutine`, `operation` | `None` |

  The type is then required: `var count: int`. A variable without value and type
  (`var count`) is an error.

### 7.5 Name resolution and shadowing

A name is looked up from the nearest declaration outwards:

1. in a function: its locals and parameters;
2. in a handler: then the instance variables of its object;
3. then the global variables;
4. then the authored identifiers of the game (§3.8).

The nearest declaration wins, also for assignment: `door_locked = False` changes the global
`door_locked` unless a local or instance variable of that name is visible, and `var door_locked =
False` in a function makes a *new* local variable. Declaring a name that hides another visible
variable is allowed, with a **warning** naming both places:

```text
Rooms/Kitchen.sch:6:6: warning: Variable 'score' shadows the global variable 'score'.
    note: The global variable is declared in 'Scripts/Global.sch' on line 1. Here 'score' means the new variable; ...
```

This applies to locals and parameters hiding instance or global variables or authored identifiers,
and to instance variables hiding globals or authored identifiers. Variables cannot use the name of a function, native, enum or reserved
name.

## 8. Behaviours

A **behaviour** declaration says what a room, actor, object, inventory item or interface scene does: its **handlers**
(the functions the engine runs for events such as entering the room, talking to an actor or
using an object) and its private instance variables (§7.3).

| Declaration | In | Runs for | `self` |
|---|---|---|---|
| `room:` | a room script, at most once | the room | none |
| `actor:` | an actor script, at most once | each actor that uses the script | the actor (type `actor`) |
| `object NAME:` | a room or interface script, once per object | the object with id `NAME` in that room or scene | the object (type `object`) |
| `interface:` | an interface script, at most once | each interface that uses the script | the scene (type `interface`) |
| `item:` | an item script, exactly once when the resource references the script | each item that uses the script | the item (type `item`) |

```python
# Rooms/Kitchen/Kitchen.sch
var oven_repaired: bool = False          # global (§7.2)

room:
	var visits: int = 0                   # this room instance's own
	func ready():
		visits += 1
		describe()                        # a handler of the same declaration
	func describe():
		print("The kitchen, visit " + str(visits))

object oven:
	var inspections: int = 0
	func look_at():
		inspections += 1
		print("An old oven.")
	func use():
		oven_repaired = True
		award_points(10)                  # a global function of another file
```

```python
# Actors/Cook/Cook.sch
actor:
	var conversations: int = 0
	func talk_to():
		conversations += 1
		greet()
	func greet():
		set_direction(self, Direction.SOUTH)
		print("Good morning!")
```

The complete room example is [Examples/kitchen.sch](Examples/kitchen.sch).

### 8.1 Syntax

```text
room:                      actor:                      object NAME:
	var NAME ...              var NAME ...               var NAME ...
	func HANDLER(...):         func HANDLER(...):         func HANDLER(...):
		block                      block                       block
```

* Behaviour declarations are top-level declarations, like `func`. They cannot be nested and
  cannot appear inside a function. `room`, `actor`, `item` and `interface` are contextual declaration names: only at the start of a
  top-level line, followed by `:`, do they begin a declaration; elsewhere they are ordinary
  names.
* The body is an indented block (one tab, §2.1) of `func` declarations (the handlers) and `var`
  declarations (instance variables, §7.3). It contains nothing else: no statements, `pass`,
  `extern func` or nested declarations. A declaration without a body is an error ("Expected an
  indented block of handler functions"); leave it out instead.
* Handlers are ordinary functions: typed parameters, an optional return type, the usual
  statements, `wait()`/`yield()`, calls of global functions and natives.
* Each unnamed behaviour belongs in a source of the corresponding role and may occur once
  per script. Object declarations belong to room and interface scripts.
* Object names follow the identifier rules (§2.3) and cannot be a reserved name. They must be
  unique in the file. They belong to their room: they are not game-wide names, so another room
  may have an object of the same name, and an object may be named like a function.
* Handler names must be unique within their declaration. Different declarations may use the
  same names: every room may have a `ready()`, every object a `look_at()`. A handler named like a
  global function hides it inside its declaration, with a warning.

### 8.2 Resources and scripts

* A room's objects and actors — their identifiers, sprites, positions and state — are defined by
  the **room resource**, not by the script. The object name of a declaration is the object's
  identifier in the room resource (`object blender:` belongs to the room object with id
  `"blender"`).
* An actor's script belongs to its **actor resource** (`*.actor.json`), so every actor using
  that resource, in any room, runs the same `actor:` handlers, each with its own `self` and
  instance variables — two guards placed as `guard_west` and `guard_east` share one script.
* An item's optional script belongs to its `.item.json` resource. Each item has its own
  `self` and private variables, even if it shares source with another item. Global declarations
  in the item source participate in the game-wide program.
* Interface scripts can contain `interface:` handlers and `object NAME:` handlers for that
  scene's objects. The optional scene handlers `init()` and `exit()` run synchronously when a
  scene instance is created and before it is destroyed; persistent scenes are created at game
  startup in manifest order. [Startup and ownership](../Architecture/Adventure.md#interface-lifecycle)
* A declaration **does not create anything**: not the room, not an actor, not an object, and
  it assigns no ids. It is a named scope of functions and variables, not a class: no
  constructors or inheritance, and its variables are private to its handlers (§7.3).
* A room object without a declaration (or without a handler for some event) simply has no
  script behaviour for it.

### 8.3 Dispatch

The engine (the adventure runtime) invokes a handler by **behaviour instance and event name**:
the room, an actor or an object, with the arguments the event provides.

* The event name is the handler name. Any name can be used: the language and the VM have no
  fixed list of events (`look_at`, `use`, `talk_to`, `ready` … are conventions of the game). The
  room handlers `init`, `ready` and `exit` are the conventions of the room lifecycle (later
  milestones); they are ordinary names.
* If the behaviour has no such handler, nothing happens. **A missing handler is not an error.**
* A handler runs as a coroutine (§9), so it may `wait()` or `yield()`. A runtime error inside a
  handler is reported like any other (§10), with the handler named `object.handler`
  (`room.ready`, `actor.talk_to`).
* The arguments must match the handler's parameters, as for any call.
* Animation clips can name events on their timeline (`footstep`); playing the clip calls the
  handler of that name, without arguments, on the actor, object or inventory item that plays it
  ([Adventure.md](../Architecture/Adventure.md#animation-events)): `func footstep():`.
* There is no fallback: no default handler, and no automatic dispatch to the other object of a
  "use A with B" interaction. The engine decides which handler to invoke.

The engine API is `ScriptHost::dispatch` ([Runtime.md](Runtime.md#behaviour-handlers-and-dispatch)).

### 8.4 Calls within a behaviour

* A handler may call the other handlers of **its own declaration** by name, as an ordinary
  call: `greet()` in `talk_to()` above. The call runs for the same room, actor or object: the
  same `self` and the same instance variables. A handler may also `spawn` its declaration's
  handlers (§9.2); the new coroutine runs for the same instance too.
* Inside a declaration, a name is called in this order: its own handlers, then global functions
  and natives.
* Global functions cannot call handlers, and no handler can call the handlers of another
  declaration (another object, the room, an actor): such a name is "Undefined function". Put
  shared code in a global function and pass what it needs.

### 8.5 self

* Inside actor, object, item or interface handlers, `self` has the concrete type of the
  current instance. Each instance has its own handle, including objects recreated on another room visit.
* A room is not an entity: `room:` handlers have no `self` ("'self' is not available in room
  handlers"); they reach their actors and objects with engine functions such as `get_actor`.
* Global functions have no `self`, even when declared in an actor script: a function's file is
  where it is written, not who it runs for. Pass the entity as a parameter:

  ```python
  func greet_character(character: actor):
  	set_direction(character, Direction.SOUTH)
  ```

* `self` cannot be assigned, declared or used as a parameter name. It stays valid for the whole
  run of the handler, also across `wait()`, `yield()` and calls. If the engine destroys the
  entity meanwhile, the handle does not move to another entity: the next native call with it is
  a runtime error.
* References follow §3.3: they can be stored, passed, returned and compared, and have no members.
  Scripts access engine-owned entity state through native functions.

### 8.6 Scopes

| Scope | Contains |
|---|---|
| Game | the global variables and functions, natives (interfaces and `extern func`) and enums of every file (§1) |
| Script (room) | the room's object names |
| Behaviour | the handlers and instance variables of one declaration |
| Function | parameters and local variables (§7) |
| Handler context | the instance it runs for: `self` and the instance variables |

The adventure interface exposes [dynamic entity events](../Architecture/Adventure.md#dynamic-entity-events).
`trigger_event(target, event, ...arguments)` invokes a live entity or interface handler and
returns whether it ran successfully. The compiler records each trailing argument's type.
The runtime resolves the handler and checks its signature, using the same widening rules
as ordinary calls. `has_event(target, event)` checks the name immediately.

`interact(character, target, event, ...arguments)` captures the typed values before
approaching a room target. Arrays share storage through the call. `walk_to_entity` and
`interact` skip the approach for interface objects and items. [Combined interactions](../Architecture/Adventure.md#combined-interactions)

`set_cursor(id)` selects a named cursor, with an empty ID selecting the operating-system
cursor. `set_cursor(item)` uses the item's sprite. `get_cursor()` and `get_cursor_item()`
report the respective selections. [Software cursors](../Architecture/Adventure.md#software-cursors)
`set_cursor_visible(visible)` controls whether the current cursor is shown in the
focused viewport, and `is_cursor_visible()` reports that setting. These calls run
immediately. The game build validates literal IDs, and the runtime validates computed IDs.

## 9. Coroutines

Script functions run as **coroutines** on the game thread, managed by the engine's scheduler
([Runtime.md](Runtime.md#scheduler)). The engine starts a coroutine by calling a global function
or by dispatching a handler (§8.3); several coroutines run concurrently, interleaved cooperatively:

* A coroutine runs until it calls `wait()` or `yield()`, finishes, fails, or uses up its
  instruction budget for the current frame. Then the next coroutine runs.
* Waiting never blocks the game: a waiting coroutine costs nothing until its time has come.
* `wait()` measures **game time**: the sum of the frame deltas the engine gives the scheduler
  (clamped like all game time, and paused while the application is suspended).
* A coroutine that waits or yields resumes in a later frame, never in the same one.
* Coroutines run in the order they were started; within one frame the order is deterministic.

### 9.1 Calls are sequential

An ordinary call runs the function to its end before the caller continues. If the function waits,
the caller waits with it: a call never creates a coroutine.

```python
patrol(guard)              # returns only when patrol returns
walk_to(hero, vec2(500, 800))
```

Engine functions behave the same way. Some return at once (`set_position`), some suspend the
caller until the action they started is done (`walk_to`), and some start an operation in the
background and return a reference to it (`play_animation`). Which one a function is belongs to
its contract ([Runtime.md](Runtime.md#native-functions)); calls look the same.

### 9.2 spawn

`spawn f(arguments)` starts a call as a new, independent coroutine and continues at once:

```python
func start_scene(guard: actor, hero: actor):
	var task: coroutine = spawn patrol(guard)
	spawn walk_to(guard, vec2(900, 600))    # an engine function, spawned directly
	walk_to(hero, vec2(500, 800))
```

* The callee is a script function, a handler of the spawning handler's own declaration (§8.4)
  or an engine function. Language intrinsics and engine functions with an `any` parameter (`print`) cannot be spawned.
* The arguments are type-checked as for a call and evaluated **once**, in the spawning
  coroutine, before the new one is scheduled.
* The new coroutine has its own parameters, variables and call stack. It first runs in the next
  frame, after the coroutines that already exist, in spawn order. It never runs inside the
  spawning coroutine.
* `spawn` is an expression of type `coroutine`; it may also stand alone as a statement.
* A spawned coroutine is independent: it keeps running after the coroutine that spawned it
  returns or is cancelled. It belongs to the same owner as the coroutine that spawned it, e.g. the
  room whose handler spawned it: when the room is destroyed, it is cancelled too.
* **Ownership follows who started a coroutine, not where its function is written.** A room's
  and its objects' handlers run for the room, an actor's handlers for that actor (both end when
  the room is destroyed), and a global function the game starts itself runs for the game session.
  Calling or spawning a global function keeps the owner: `spawn delayed_reward()` in a room
  handler ends with the room, the same function started by the game lives on
  ([Adventure.md](../Architecture/Adventure.md#coroutine-ownership)).
* A spawned function's result is discarded.

### 9.3 Coroutine references and cancel

A `coroutine` value identifies one invocation: two spawns of the same function give different
references. It can be stored, passed and returned, but not compared or printed into strings.

`cancel(task)` stops the coroutine. It never runs another statement, and everything it held is
released: its frames and values, and its wait. Cancelling a coroutine that has ended, or
cancelling it twice, does nothing. A reference never points to another invocation, even after
the coroutine is gone.

A coroutine can be stopped while it runs, for example by an engine function it called that
unloads its room. It stops when that call returns.

### 9.4 Engine operations and wait(operation)

Some engine functions start an operation and return an `operation` reference to that one
operation (`var playback: operation = play_animation(hero, "wave")`).

`wait(op)` suspends the calling coroutine until the operation ends:
- **completed:** the coroutine continues. If the operation has already completed, `wait` returns
  at once;
- **cancelled or replaced** (for example by another animation): the waiting coroutine is
  cancelled.

An operation that never ends by itself (a looping animation) cannot be waited for: `wait(op)` is
a runtime error. Only the calling coroutine waits; the game, other scripts and the operation
itself go on.

The reference stays valid after the operation has ended, so a later `wait` sees the outcome of
*this* operation even if others have started since. Operation references do not keep entities
alive.

## 10. Runtime errors

A runtime error stops the coroutine (other coroutines continue). The error names the script
file, function, line and column, and the call stack. Runtime errors are:

| Error | Cause |
|---|---|
| Integer overflow | `int` arithmetic out of range (§4.2) |
| Division by zero | §4.2 |
| Cannot convert float … to int | `int()` of NaN, infinity or out-of-range float |
| range() step must not be zero | §5.2 |
| Call depth limit exceeded | unbounded recursion (default limit 200) |
| String too long | a string beyond 16 MiB |
| Native function error | an engine function reported an error, e.g. `wait(-1.0)` |
| Execution limit exceeded | the coroutine executed more instructions in one frame than its budget (default 100 000), e.g. an endless loop without `wait`/`yield` |

There is no exception handling: errors cannot be caught by scripts.

## 11. Differences from Python

Deliberate, so that scripts stay predictable and fast to check:

* Static types, checked before running; no dynamic typing and no truthiness (`if count:` is an
  error, write `if count > 0:`).
* Only tabs indent, one tab per level.
* `None` is the return type of functions without a result and the null value of reference types.
* Integers are 64-bit and overflow is an error (Python integers are unbounded).
* Variables are declared with `var`, are block-scoped and must be declared before use; a local
  cannot hide another local, and hiding a global or instance variable is a warning. There is no
  `global` keyword: assigning a global's name assigns the global.
* `for` iterates over `range(...)` or a snapshot of a typed array. Loops have no `break`,
  `continue` or `else`.
* Comparisons do not chain; `and`/`or` return `bool`, not an operand.
* Enums are scoped and not integers; `vec2` is a built-in value type.
* No classes (`room:`, `actor:` and `object` declarations are named groups of handlers, §8), closures, generators,
  decorators, exceptions, imports, dicts, `**`, `//=` and `%=`, conditional expressions,
  f-strings or `global`.
* Function parameters require types; there are no default or keyword arguments.
* `wait`/`yield` are functions provided by the engine, not keywords.

## 12. Limitations (version 4.7)

* No nested arrays, array slicing, dictionaries or general structures.
* No `break`/`continue`, `//=` or `%=`.
* No spawned blocks, closures or function values; no joining of coroutines (`wait(coroutine)`),
  no coroutine groups or structured concurrency.
* No modules or imports: the files of a game form one program (§1). No constants (`const`);
  global and instance variables start at constant values only (§7.4).
* Behaviours (§8): no `self.property` access (other entities' variables are private, engine
  state goes through natives), no calls of another entity's handlers, no default or fallback
  handlers.
* Up to 255 parameters per function, 65 535 registers per function and 65 536 distinct constants
  per file.
* `print` output is the only built-in output; everything else comes from engine natives.

## Appendix: grammar

```text
module      := (NEWLINE | variable | function | extern | behaviour | enum)* EOF
variable    := "var" NAME [":" type] ["=" expr] NEWLINE        (no value: the type is required)
function    := "func" NAME "(" [params] ")" ["->" type] ":" block
behaviour   := ("room" | "actor" | "item" | "interface" | "object" NAME) ":" NEWLINE INDENT (function | variable)+ DEDENT
extern      := "extern" "func" NAME "(" [params] ")" ["->" type] NEWLINE
enum        := "enum" NAME ":" NEWLINE INDENT (NAME NEWLINE)+ DEDENT
params      := param ("," param)* [","]
param       := NAME ":" type
type        := "int" | "float" | "bool" | "string" | "vec2" | "actor" | "object" | "item" | "interface" | "entity"
             | "coroutine" | "operation" | "None" | NAME            (NAME: an enum)
             | "array" "[" type "]"                            (one scalar element type)
block       := NEWLINE INDENT statement+ DEDENT
statement   := variable
             | NAME ["." NAME] ("=" | "+=" | "-=" | "*=" | "/=") expr NEWLINE   (assignment)
             | postfix "[" expr "]" "=" expr NEWLINE          (indexed assignment)
             | expr NEWLINE                                   (a call)
             | "if" expr ":" block ("elif" expr ":" block)* ["else" ":" block]
             | "while" expr ":" block
             | "for" NAME "in" (expr | "range" "(" expr ["," expr ["," expr]] ")") ":" block
             | "return" [expr] NEWLINE
             | "pass" NEWLINE
expr        := or
or          := and ("or" and)*
and         := not ("and" not)*
not         := "not" not | comparison
comparison  := sum [("==" | "!=" | "<" | "<=" | ">" | ">=" | "in") sum]
sum         := term (("+" | "-") term)*
term        := unary (("*" | "/" | "//" | "%") unary)*
unary       := "-" unary | postfix
postfix     := primary ("." NAME | "[" expr "]")*
primary     := INT | FLOAT | STRING | "True" | "False" | "None" | "self"
             | "spawn" NAME "(" [expr ("," expr)* [","]] ")"
             | "[" [expr ("," expr)* [","]] "]"
             | NAME | NAME "(" [expr ("," expr)* [","]] ")" | "(" expr ")"
```

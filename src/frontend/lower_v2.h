#ifndef CZ_FRONTEND_LOWER_V2_H
#define CZ_FRONTEND_LOWER_V2_H

#include "../common/diag.h"
#include "../common/str.h"
#include "ast.h"

#include <stdbool.h>

/*
 * Pre-sema AST transformation pass for v2.1 language features:
 *   1. Trait / Impl validation (checks missing trait methods -> CZ060) &
 *      static method lowering (`impl Type { fn m(self: *Type, ...) }` -> `Type__m(...)`,
 *      method calls `obj.m(args)` -> `Type__m(&obj, args)` / `Type__m(obj, args)`).
 *   2. Generic function monomorphization (`fn id<T>(x: T) -> T` + `id<i32>(42)` ->
 *      cloned concrete `fn id__i32(x: i32) -> i32` + rewritten call site).
 *   3. Async/Await state-machine lowering:
 *      `async fn foo(...) -> T { ... await bar() ... }` lowers into a pollable
 *      cooperative state struct (`foo__Frame { state: i32, done: bool, result: T, ... }`)
 *      plus `fn foo__poll(f: *foo__Frame) -> bool`, `fn foo__spawn(...) -> foo__Frame`,
 *      and `fn foo(...) -> T` driving `while !foo__poll(&frame) {}` to completion!
 */
bool lower_v2_program(Program *program, StrView source_text, DiagList *diags);

#endif /* CZ_FRONTEND_LOWER_V2_H */

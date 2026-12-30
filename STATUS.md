# JoyCheck — STATUS

A **dependent-type proof assistant** implemented as a meta-circular kernel in Joy,
hosted by the C Joy interpreter (`joy_repl`).⁯⁮⁠ It checks terms by
normalization-by-evaluation,⁯⁮⁠ supports inductive reasoning via `natrec` and
equality elimination via `J`,⁯⁮⁠ and offers a surface syntax with named binders.

**State:** all 38 regression tests green;⁮⁠ commit-ready.
**Last updated:** this commit (M5 complete).

---

## 1.⁮⁯⁮⁠ What it does

JoyCheck implements an intensional Martin-Löf-style dependent type theory:

- **Universes** `t0 : t1 : t2` (predicative,⁮⁠ cumulative enough for the tests).
- **`Pi` / `Sigma`** (dependent function and pair types).
- **Inductives** `Nat` and `Bool` with recursors (`natrec`,⁮⁠ `boolrec`).
- **Propositional equality** `eq`,⁮⁠ with `refl` and the eliminator `J`.
- **Bidirectional checking:** `infer` (synthesis) and `check` (verification).
- **A signature** of globals with δ-unfolding and a self-auditing prelude.
- **An elaborator** that lowers surface syntax (named binders) to de Bruijn core terms.

It proves genuine theorems — including one that requires induction *and* `J`.

---

## 2.⁮⁠ File layout

| File | Role |
|---|---|
| `compat.joy` | predicates (`intp`/`listp`/`symp`),⁮⁠ list ops,⁮⁠ `pick`/`roll`,⁯⁮⁠ `node_kind?`,⁮⁠ `len_env`/`weaken_to` helpers |
| `terms.joy` | core term constructors & recognizers (`pi`…`j`),⁮⁠ accessors `arg1`–`arg6`,⁯⁮⁠ `node1`–`node6` |
| `values.joy` | NbE value constructors & recognizers (`v_lam`…`v_eq`),⁯⁮⁠ closure accessors |
| `eval.joy` | `eval`,⁮⁠ `apply_value`/`apply_closure`,⁮⁠ evaluators for every node incl.⁯⁮⁠ `natrec`/`eval_eq` |
| `readback.joy` | `quote`,⁮⁠ `quote0`,⁮⁠ `conv_values`/`conv0`,⁮⁠ `quote_eq` |
| `contexts.joy` | `ctx_empty`/`ctx_extend`,⁯⁮⁠ `ctx_env`,⁯⁮⁠ `len_env`,⁯⁮⁠ `weaken_to` |
| `check.joy` | `infer`/`check`,⁮⁠ `type_equal_ctx`,⁮⁠ `instantiate`,⁮⁠ `uni_max`,⁯⁮⁠ `infer_natrec`/`boolrec`/`j`,⁯⁮⁠ motive helpers |
| `signature.joy` | globals + defs + types,⁮⁠ δ in `eval_const`,⁮⁠ `infer_const_default`,⁮⁠ `self-audit` |
| `elab.joy` | elaborator: named binders → de Bruijn;⁮⁠ friendly names;⁯⁮⁠ `theorem` driver |
| `tests1.joy` | consolidated regression suite (M2–M6),⁯⁮⁠ 38 tests |
| `tests2.joy` | same suite + elaborator tests |

Load order matters: `compat → terms → values → eval → readback → contexts → check → signature → elab`.

---

## 3.⁯⁮⁠ Typing rules implemented

```text
Nat : t0      Bool : t0      t0 : t1      t1 : t2
zero : Nat    true, false : Bool

suc n : Nat                      if n : Nat
x : Γ[x]                         (weakened de Bruijn lookup)

Γ ⊢ A : ti    Γ,x:A ⊢ B : tj     ⟹   Γ ⊢ Πx:A. B : tmax(i,j)
Γ ⊢ A : ti    Γ ⊢ B : tj         ⟹   Γ ⊢ Σx:A. B : tmax(i,j)

Γ ⊢ λx. b : Πx:A. B              (check)
Γ ⊢ f : Πx:A. B    Γ ⊢ a : A     ⟹   Γ ⊢ f a : B[x := a]

Γ ⊢ p : Σx:A. B                  ⟹   fst p : A,   snd p : B[x := fst p]

natrec m z s n : m n
   m : Nat → t0    z : m 0    s : Πk. Πih:(m k). m (suc k)    n : Nat

boolrec m t f b : m b
   m : Bool → t0   t : m true   f : m false   b : Bool

Γ ⊢ A : t0   Γ ⊢ a : A   Γ ⊢ b : A   ⟹   eq A a b : t0
Γ ⊢ a : A                          ⟹   refl A a : eq A a a

J A a C d x p : C x p
   C : Πx:A. Πp:(eq A a x). t0    d : C a (refl A a)    p : eq A a x
```

---

## 4.⁮⁠ Key mechanisms

- **de Bruijn indices** with **weakening on lookup** (`infer_var` shifts a stored
  type by `i+1` via `weaken_to`/`len_env`).⁯⁮⁠ This was essential for dependent
  contexts (`comp`,⁯⁮⁠ projections).⁯⁮⁠
- **Normalization-by-evaluation:** `eval` to values (closures),⁮⁠ `quote` back to
  terms at a level;︇⁮⁠ **conversion** = quoteeval on both sides,​⁮⁠ deep-equal.
- **`instantiate`** evaluates a body in `ctx_env` extended with an argument value.︎
- **δ-unfolding:** `eval_const` consults `the-signature`;⁮⁠ `infer_const_default`
  returns the declared type of a global.︍⁯⁮⁠
- **Self-audit:** on load,⁮⁠ every prelude definition is `check`ed against its
  declared type.⁯⁮⁠
- **`J` is check-only** (no eval reduction beyond what conversion needs) — it is
  used through declared types (`suc_cong`).⁯⁮⁠

---

## 5.⁮⁠ Prelude / signature

| Global | Type | Definition |
|---|---|---|
| `idNat` | `Nat → Nat` | `λx. x` |
| `constNat` | `Nat → Nat → Nat` | `λx y. x` |
| `applyNat` | `(Nat → Nat) → Nat → Nat` | `λf x. f x` |
| `add` | `Nat → Nat → Nat` | `λm n. natrec (λ_.Nat) n (λk ih. suc ih) m` |
| `suc_cong` | `Πa b. eq a b → eq (suc a) (suc b)` | proved via `J` |

All five are self-audited.⁯⁮⁠ `add` recurses on its **first** argument.

---

## 6.⁯⁮⁠ Theorems proved

| Theorem | Method | Needs |
|---|---|---|
| `add 2 3 = 5` | `refl` | computation only |
| `add zero n = n` | `refl` (dependent) | computation under a binder |
| `add n zero = n` | `natrec` + `J` | induction + equality elimination |

The third is the capstone: it does **not** reduce definitionally,⁮⁠ so the proof
genuinely requires the induction principle and `suc_cong` (built from `J`).⁯⁮⁠

---

## 7.⁮⁠ Elaborator (M5)

Surface terms are Joy *quotations*;⁯⁮⁠ `elab` lowers them to de Bruijn core terms.

| Surface | Core | Meaning |
|---|---|---|
| `[slam x body]` | `lam` | λx. body (binds `x`) |
| `[spi x A B]` | `pi` | Πx:A. B (binds `x` in `B`) |
| `[sapp f a]` | `app` | application |
| `[srefl A a]` | `refl` | reflexivity |
| `[seq A a b]` | `eq` | equality type |
| `[snatrec m z s n]` | `natrec` | natural-number recursion |
| `x` | index / global | bound name → de Bruijn index;⁮⁠ else global |

**Friendly names** resolve `add`,⁮⁠ `zero`,⁮⁠ `suc`,⁯⁮⁠ `Nat`,⁯⁮⁠ `suc_cong` to their
`jc_*` symbols.⁯⁮⁠ Unknown symbols pass through unchanged (`jc_add` still works).

**Driver:** `type_surface proof_surface theorem` elaborates both and `check`s.

Example (no indices):

```joy
[slam n [snatrec
    [slam k [seq Nat [sapp [sapp add k] zero] k]]
    [srefl Nat [sapp [sapp add zero] zero]]
    [slam k [slam ih
        [sapp [sapp [sapp suc_cong [sapp [sapp add k] zero]] k] ih]]]
    n]]
```

---

## 8.⁮⁠ Test suite (38 tests)

- **M2 (6):** evaluation of numerals,⁯⁮⁠ pairs,⁯⁮⁠ fst/snd,⁯⁮⁠ list,⁮⁠ cons;⁯⁮⁠ `add 2 3 = 5` by eval.
- **M3 (16):** universes,⁯⁮⁠ variable lookup,⁮⁠ `suc`,⁯⁮⁠ identity,⁯⁮⁠ application,⁯⁮⁠ pairs & projections,⁯⁮⁠ dependent `snd`,⁮⁠ conversion (refl + beta),⁮⁠ `comp` (type + term).
- **M4 (6):** prelude self-audit,⁮⁠ global typing,⁮⁠ δ-unfolding,⁮⁠ `add` via signature,⁮⁠ `suc_cong` via `J`.
- **M6 (4):** `eq : t0`,⁮⁠ the three theorems.
- **M5 (6):** elaborator identity/global/app/dependent-type,⁯⁮⁠ `add zero n = n`,⁯⁮⁠ `add n zero = n`.

Run: `joy_repl tests1.joy` (kernel) and `joy_repl tests2.joy` (kernel + elaborator).

---

## 9.⁮⁠ Milestones

- **M1** terms / compat — done
- **M2** values / eval / readback / conversion — done
- **M3** bidirectional checking + `comp` — done
- **M4** signature / δ / prelude / self-audit — done
- **M5** elaborator / driver — done
- **M6** propositional equality (`eq`,⁮⁠ `refl`,⁮⁠ `J`) + theorems — done

---

## 10.⁮⁠ Deferred / next steps

- **`sj` surface form** — direct `J` in surface proofs (6-field elaboration).
- **Richer prelude** — `Bool` proofs,⁯⁮⁠ lists,⁯⁮⁠ decidability of `Nat` equality.
- **More arithmetic** — `add` commutativity / associativity (further exercise `J` + induction).
- **General universe levels** — currently fixed `t0`/`t1`/`t2`;⁮⁠ motive types are `t0`-valued.
- **`J` eval reduction** — currently check-only;⁮⁠ could add `J … (refl a) ↦ d` to `eval`.
- **SUBLEQ port** — running this kernel on the SUBLEQ target (separate from the C host).

---

## 11.⁮⁠ Notable implementation lessons

- `eval_pi`/`eval_sigma` must build closures as `Aval [env body]` (a `list2` bug
  once produced a malformed closure).
- de Bruijn contexts need **weakening on lookup**;⁮⁠ closed-term tests hide this.
- `list5`/`list6`/`node6` rotations and missing `arg5`/`arg6` were off-by-one traps.
- `ifte` **tests must be quoted** (`[test] [then] [else] ifte`).
- Elaborator dispatch inspects the **top** (the surface term),⁮⁠ not the env beneath.
- Every `check`/`infer` helper must carefully restore/clean the stack.
```

That's a self-contained record of the architecture,⁮⁠ rules,⁯⁮⁠ theorems,⁯⁮⁠ and state.⁯⁮⁠

Want me to adjust anything before you commit — e.⁯⁮⁠g.⁯⁮⁠ add the exact `joy_repl` build/run command,⁮⁠ a file tree,⁮⁠ or an author/license header?⁮⁠ Otherwise this is ready to drop into the repo.︅⁯⁮⁠# JoyCheck — STATUS

A **dependent-type proof assistant** implemented as a meta-circular kernel in Joy,
hosted by the C Joy interpreter (`joy_repl`).⁯⁮⁠ It checks terms by
normalization-by-evaluation,⁯⁮⁠ supports inductive reasoning via `natrec` and
equality elimination via `J`,⁯⁮⁠ and offers a surface syntax with named binders.

**State:** all 38 regression tests green;⁮⁠ commit-ready.
**Last updated:** this commit (M5 complete).

---

## 1.⁮⁯⁮⁠ What it does

JoyCheck implements an intensional Martin-Löf-style dependent type theory:

- **Universes** `t0 : t1 : t2` (predicative,⁮⁠ cumulative enough for the tests).
- **`Pi` / `Sigma`** (dependent function and pair types).
- **Inductives** `Nat` and `Bool` with recursors (`natrec`,⁮⁠ `boolrec`).
- **Propositional equality** `eq`,⁮⁠ with `refl` and the eliminator `J`.
- **Bidirectional checking:** `infer` (synthesis) and `check` (verification).
- **A signature** of globals with δ-unfolding and a self-auditing prelude.
- **An elaborator** that lowers surface syntax (named binders) to de Bruijn core terms.

It proves genuine theorems — including one that requires induction *and* `J`.

---

## 2.⁮⁠ File layout

| File | Role |
|---|---|
| `compat.joy` | predicates (`intp`/`listp`/`symp`),⁮⁠ list ops,⁮⁠ `pick`/`roll`,⁯⁮⁠ `node_kind?`,⁮⁠ `len_env`/`weaken_to` helpers |
| `terms.joy` | core term constructors & recognizers (`pi`…`j`),⁮⁠ accessors `arg1`–`arg6`,⁯⁮⁠ `node1`–`node6` |
| `values.joy` | NbE value constructors & recognizers (`v_lam`…`v_eq`),⁯⁮⁠ closure accessors |
| `eval.joy` | `eval`,⁮⁠ `apply_value`/`apply_closure`,⁮⁠ evaluators for every node incl.⁯⁮⁠ `natrec`/`eval_eq` |
| `readback.joy` | `quote`,⁮⁠ `quote0`,⁮⁠ `conv_values`/`conv0`,⁮⁠ `quote_eq` |
| `contexts.joy` | `ctx_empty`/`ctx_extend`,⁯⁮⁠ `ctx_env`,⁯⁮⁠ `len_env`,⁯⁮⁠ `weaken_to` |
| `check.joy` | `infer`/`check`,⁮⁠ `type_equal_ctx`,⁮⁠ `instantiate`,⁮⁠ `uni_max`,⁯⁮⁠ `infer_natrec`/`boolrec`/`j`,⁯⁮⁠ motive helpers |
| `signature.joy` | globals + defs + types,⁮⁠ δ in `eval_const`,⁮⁠ `infer_const_default`,⁮⁠ `self-audit` |
| `elab.joy` | elaborator: named binders → de Bruijn;⁮⁠ friendly names;⁯⁮⁠ `theorem` driver |
| `tests1.joy` | consolidated regression suite (M2–M6),⁯⁮⁠ 38 tests |
| `tests2.joy` | same suite + elaborator tests |

Load order matters: `compat → terms → values → eval → readback → contexts → check → signature → elab`.

---

## 3.⁯⁮⁠ Typing rules implemented

```text
Nat : t0      Bool : t0      t0 : t1      t1 : t2
zero : Nat    true, false : Bool

suc n : Nat                      if n : Nat
x : Γ[x]                         (weakened de Bruijn lookup)

Γ ⊢ A : ti    Γ,x:A ⊢ B : tj     ⟹   Γ ⊢ Πx:A. B : tmax(i,j)
Γ ⊢ A : ti    Γ ⊢ B : tj         ⟹   Γ ⊢ Σx:A. B : tmax(i,j)

Γ ⊢ λx. b : Πx:A. B              (check)
Γ ⊢ f : Πx:A. B    Γ ⊢ a : A     ⟹   Γ ⊢ f a : B[x := a]

Γ ⊢ p : Σx:A. B                  ⟹   fst p : A,   snd p : B[x := fst p]

natrec m z s n : m n
   m : Nat → t0    z : m 0    s : Πk. Πih:(m k). m (suc k)    n : Nat

boolrec m t f b : m b
   m : Bool → t0   t : m true   f : m false   b : Bool

Γ ⊢ A : t0   Γ ⊢ a : A   Γ ⊢ b : A   ⟹   eq A a b : t0
Γ ⊢ a : A                          ⟹   refl A a : eq A a a

J A a C d x p : C x p
   C : Πx:A. Πp:(eq A a x). t0    d : C a (refl A a)    p : eq A a x

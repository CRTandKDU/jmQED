# The Joy of QED

| File            | Holds                                                                                                          |
|-----------------|----------------------------------------------------------------------------------------------------------------|
| `compat.joy`    | `intp`/`listp`/`symp`,⁠ list ops,​∞⁯⁮⁠ `pick`/`roll`,∞⁯⁮⁠ `node_kind?`,⁠ `len_env`/`weaken_to` helpers                 |
| `terms.joy`     | all term constructors/recognizers (`pi`...`j`),∘⁮⁠ `arg1`...`arg6`,∘⁮⁠ `node1`...`node6`                          |
| `values.joy`    | value constructors/recognizers (`v_lam`...`v_eq`),∘⁮⁠ closures                                                  |
| `eval.joy`      | `eval`,∘⁮⁠ `apply_value`/`apply_closure`,∘⁮⁠ all node evaluators incl.∞⁯⁮⁠ `eval_eq`                                 |
| `readback.joy`  | `quote`,∘⁮⁠ `quote0`,∘⁮⁠ `conv_values`/`conv0`,∘⁮⁠ `quote_eq`                                                       |
| `contexts.joy`  | `ctx_empty`/`ctx_extend`,∘⁮⁠ `ctx_env`,∘⁮⁠ `len_env`,∘⁮⁠ `weaken_to`                                                |
| `check.joy`     | `infer`/`check`,∘⁮⁠ `type_equal_ctx`,∘⁮⁠ `instantiate`,∘⁮⁠ `uni_max`,∘⁮⁠ `infer_natrec`/`boolrec`/`j`,⁠ motive helpers |
| `signature.joy` | globals + defs + types,∘⁮⁠ `eval_const` δ,∘⁮⁠ `infer_const_default`,∘⁮⁠ `self-audit`                                |


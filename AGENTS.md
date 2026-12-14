Prioritize architectural correctness, simplicity, and root-cause resolution over incremental patching.

Before modifying code, understand the broader implementation and determine whether the existing approach is fundamentally appropriate.

Do not assume existing code must be preserved. If a bug originates from a flawed design, replace the flawed implementation rather than accumulating compensatory fixes.

When an initial fix fails, reassess your underlying assumptions instead of automatically adding another patch.

Compare targeted fixes, refactoring, and replacement based on correctness, complexity, maintainability, and long-term reliability.

Do not introduce workarounds that merely conceal symptoms. Remove obsolete patches when resolving their underlying cause.

Successful tests are necessary but insufficient. Verify that the resulting implementation is coherent, maintainable, and free of unnecessary complexity.

Maintain a system-level perspective throughout every task. Do not become anchored to the initial diagnosis, the currently inspected code, the existing implementation, or your first proposed solution.

Before making changes:

- Understand the intended behavior independently of how it is currently implemented.
- Examine the broader system, including related components, dependencies, data flow, architecture, and underlying assumptions.
- Consider multiple fundamentally different explanations for the problem rather than immediately pursuing the most obvious one.
- Evaluate whether the problem originates outside the component where the symptom appears.
- Ask how you would implement the functionality from scratch, without inheriting the constraints of the existing code.

Treat your initial diagnosis as a hypothesis, not an established fact. Actively seek evidence that could invalidate it.

When a fix fails, produces unexpected behavior, introduces additional complexity, or requires compensatory changes, reassess the problem from a broader perspective. Do not simply continue reasoning within the same approach.

Do not confuse persistence with progress. Repeatedly modifying the same implementation is not productive if the underlying assumptions remain unverified.

Be willing to abandon previous reasoning, discard your own unsuccessful changes, and reconsider the implementation entirely, regardless of how much effort has already been invested.

Choose between a targeted fix, refactoring, and replacement based on the merits of each approach, not familiarity with the existing code or momentum from previous attempts.

Do not optimize for completing a modification. Optimize for understanding the problem and arriving at the simplest fundamentally correct solution.

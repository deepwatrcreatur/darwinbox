# ADR-0003: Capture before deeper graphics interception
Status: proposed.

Prototype public window capture first; benchmark and document limitations. Investigate IOSurface ownership and Linux GPU allocation/export in parallel. Only promote zero-copy path on shared-buffer evidence with explicit modifier/fence/lifetime and independent window identity. Alternative: rewrite WindowServer first (very high risk); export entire desktop (not seamless). Review R03/R04/R05/R08.

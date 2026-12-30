# ADR-0001: Linux owns hardware and presentation
Status: proposed (project mandate).

Linux already has drivers, display management and desktop integration. Use those through narrow bridges. Preserve necessary Darwin semantics rather than emulating all Mac hardware. Alternatives: traditional Hackintosh (reference only), broad framework reimplementation (high compatibility cost). Consequence: hosted kernel/bridge must provide expected Darwin ABI and graphics services; app compatibility is unproved. Review after R01/R03/R04.

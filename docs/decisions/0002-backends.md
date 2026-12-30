# ADR-0002: Backend-independent experiments
Status: proposed.

Separate native/remote Mac or VM reference from hosted arm64 and possible x86 hosted runtime. Define capability negotiation later rather than forcing equivalent semantics. Benefits: desktop prototype can proceed immediately; reference provides control group. Costs: different transports, security and latency. Do not turn VM fallback into project end goal. Revisit following R01/R02/R05.

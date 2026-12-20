# S7 Documentation

Language-neutral documentation of S7: what it is, its computational model and architecture, and the protocols every implementation speaks. Implementation documentation lives with each implementation (`../s7l2/docs/INDEX.md` for C++ and Studio, `../s7py/README.md` for Python).

Paths such as `s7l2/s7runtime/...` in these documents are relative to the repository root.

For the current C++ source version and tested application profiles, see the
[0.3.0 release notes](../s7l2/docs/RELEASE_0.3.0_NOTES.md). The
[release roadmap](../s7l2/docs/RELEASE_ROADMAP.md) tracks future work.

## Concepts and architecture

| Document | Content |
|---|---|
| [S7_VISION.md](S7_VISION.md) | Why S7 exists, goals and non-goals |
| [Scientific foundations and acknowledgements](SCIENTIFIC_FOUNDATIONS_AND_ACKNOWLEDGEMENTS.md) | Scholarly sources, MIT teaching materials, references and credits |
| [Scientific foundations: applicability and sources](S7_Scientific_Foundations_Sources.md) | Annotated primary sources and their applicability to S7 execution and physical models |
| [S7_Formal_Model.md](S7_Formal_Model.md) | Computational model: Element, Schema, Connection, State, causal memory |
| [S7_Architecture_Overview.md](S7_Architecture_Overview.md) | Core principles and architectural invariants |
| [S7_Terminology.md](S7_Terminology.md) | Official glossary |
| [S7_Architectural_Decisions.md](S7_Architectural_Decisions.md) | Architectural decisions and explicitly proposed ADRs |
| [S7_Runtime_Architecture.md](S7_Runtime_Architecture.md) | Runtime pipeline: validate → compile → execute → observe |
| [S7_Observation_Architecture.md](S7_Observation_Architecture.md) | Read-only observation subsystem, probes, Studio as observation client |
| [S7_Sample_Rate_Model.md](S7_Sample_Rate_Model.md) | Rate inference, explicit resampling, exact model time and open clock-domain work |
| [S7_Hardware_IO_Contract.md](S7_Hardware_IO_Contract.md) | Accepted sound/SDR I/O direction, initial implementation scope, ownership, clocks and faults; limited live evidence |
| [Hardware I/O live tests](../s7l2/docs/HARDWARE_IO_LIVE_TESTS.md) | Initial audio/radio experiments, two-host digital audio, failure fixes and qualification limits |

## Distributed runtime and protocols

| Document | Content |
|---|---|
| [S7_Control_Protocol_MVP.md](S7_Control_Protocol_MVP.md) | Control protocol: discovery, node info, prepare/commit deployment |
| [S7_Network_Wire_Protocol_v1.md](S7_Network_Wire_Protocol_v1.md) | Binary inter-node data-stream wire format |
| [S7_Net_Element_Contract.md](S7_Net_Element_Contract.md) | `NetSink` / `NetSource` element contract |
| [S7_Sample_Stream_Profile.md](S7_Sample_Stream_Profile.md) | Accepted sample-frame/ownership contract; C++/Python/Java services implemented, runtime integration pending |
| [S7_Frame_Interoperability.md](S7_Frame_Interoperability.md) | C++/Python/Java frame services, optional compression providers, shared wire fixtures and interoperability checks |
| [S7_Audio_and_Frame_Compression_Research.md](S7_Audio_and_Frame_Compression_Research.md) | Audio clocks, deadlines and compression research; links the initial C++ raw/lossless implementation |
| [REMOTE_NODE_INFO_AND_DEPLOYMENT.md](REMOTE_NODE_INFO_AND_DEPLOYMENT.md) | Node capability descriptor, discovery/membership, deployment model, message JSON examples |
| [IDENTITY_AND_CREDENTIAL_PROVISIONING.md](IDENTITY_AND_CREDENTIAL_PROVISIONING.md) | X.509 node identity, Studio authorization, credential lifecycle |
| [DISTRIBUTED_ADDRESSING.md](DISTRIBUTED_ADDRESSING.md) | Node, runtime, schema-instance, and element-instance identifiers |

## Conformance data

Shared by all implementations: `s7l2/s7runtime/tests/fixtures/control_v1.json` (control protocol conversation, see its `README.md`) and `s7l2/s7transport/tests/fixtures/wire_v1.json` (wire format and stream descriptors).

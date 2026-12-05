# Toolkit architecture

| Component | Responsibility |
| --- | --- |
| Producer repository | Board code, manifests, partition tables, certificates and product settings |
| Toolkit | Shared settings, isolated builds, package contents, verification and read-only checks |
| `supla-device` | Shared firmware library and ESP-IDF components |
| ESP-IDF | Compiler, configuration, build system and image generators |
| Factory station | Prepare and approve device inputs, manage keys and flash hardware |

[Builds](build.md) record source and dependency provenance. [Pinned releases](pinned-release.md)
bind the SBOM and scan to the specific firmware build. [Factory planning](factory.md) checks an
extracted package and prints a command for the station operator.

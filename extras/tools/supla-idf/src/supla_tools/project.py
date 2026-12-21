"""Resolve producer inputs independently of the toolkit checkout."""

from pathlib import Path

from .manifest import ManifestError, load_manifest


def find_project(cwd: Path) -> Path | None:
    for directory in (cwd, *cwd.parents):
        if (directory / "catalog/vendors").is_dir():
            return directory
        git_marker = directory / ".git"
        # Git ignores incomplete metadata directories, such as an empty .git.
        if git_marker.is_file() or (git_marker / "HEAD").is_file():
            break
    return None


def project_inputs(
    *, project_dir: Path | None = None, manifest: Path | None = None,
    manifest_dir: Path | None = None, cwd: Path | None = None,
) -> tuple[Path | None, tuple[Path, ...]]:
    base = (cwd or Path.cwd()).resolve()

    def absolute(path: Path) -> Path:
        return (base / path.expanduser()).resolve()

    if manifest is not None and manifest_dir is not None:
        raise ManifestError("--manifest and --manifest-dir are mutually exclusive")
    project = absolute(project_dir) if project_dir is not None else None
    if project is None and manifest is not None:
        parent = absolute(manifest).parent
        if parent.name == "vendors" and parent.parent.name == "catalog":
            project = parent.parent.parent
    if project is None:
        project = find_project(base)
    if project is not None and not project.is_dir():
        raise ManifestError(f"project directory does not exist: {project}")
    if manifest is not None:
        return project, (absolute(manifest),)
    catalog = absolute(manifest_dir) if manifest_dir is not None else (
        project / "catalog/vendors" if project is not None else None
    )
    return project, tuple(sorted(p for p in catalog.glob("*.json") if p.is_file())) if catalog else ()


def select_manifest(paths: tuple[Path, ...], product: str | None = None) -> Path:
    if not paths:
        raise ManifestError("no manifests found in project catalog/vendors; use --manifest or --manifest-dir")
    if len(paths) == 1 and product is None:
        return paths[0]
    matches = [path for path in paths if product is None or product in load_manifest(path).products]
    if not matches:
        raise ManifestError(f"unknown product {product!r} in selected manifests")
    if len(matches) > 1:
        candidates = ", ".join(str(path) for path in matches)
        raise ManifestError(f"multiple matching manifests: {candidates}; select one with --manifest")
    return matches[0]


def product_from_directory(cwd: Path) -> tuple[Path, Path, str]:
    """Find the nearest manifest product containing the current directory."""
    project, paths = project_inputs(cwd=cwd)
    matches: list[tuple[int, Path, str]] = []
    if project is not None:
        for path in paths:
            for name, product in load_manifest(path).products.items():
                board = (project / product.directory).resolve()
                if board.is_relative_to(project) and cwd.is_relative_to(board):
                    matches.append((len(board.parts), path, name))
    if project is None or not matches:
        raise ManifestError("no product matches this directory; run from a board listed in catalog/vendors")
    depth = max(match[0] for match in matches)
    nearest = [(path, name) for size, path, name in matches if size == depth]
    if len(nearest) != 1:
        names = ", ".join(f"{name} ({path.name})" for path, name in nearest)
        raise ManifestError(f"multiple products match this directory: {names}; use build PRODUCT --manifest FILE")
    manifest, name = nearest[0]
    return project, manifest, name

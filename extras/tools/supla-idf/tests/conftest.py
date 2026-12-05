"""Opt in to synthetic project integration."""

import pytest


def pytest_addoption(parser):
    parser.addoption("--integration", action="store_true", help="Include synthetic project integration tests")


def pytest_configure(config):
    config.addinivalue_line("markers", "integration: exercises a bundled synthetic project")


def pytest_collection_modifyitems(config, items):
    for item in items:
        if "integration" in item.keywords and not config.getoption("--integration"):
            item.add_marker(pytest.mark.skip(reason="requires --integration"))

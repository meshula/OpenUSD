#!/usr/bin/env python3
"""Probe that a dynamic texture plugin package is discoverable/loadable.

Run with a Python matching the live OpenUSD install (3.13 in this workspace).
The script configures PXR_PLUGINPATH_NAME before importing pxr, loads the named
plugin, and verifies the plugin TfType registered by its library.
"""
from __future__ import annotations

import argparse
import os
import sys
from pathlib import Path


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--usd-root", default=os.environ.get("USD_ROOT", "/Users/domenico/usd-261029"))
    ap.add_argument("--plugin-resource-dir", required=True)
    ap.add_argument("--plugin-name", default="hdStDynamicTextures")
    ap.add_argument("--probe-type", default="HdDynamicTextureProbeSceneIndexPlugin")
    args = ap.parse_args()

    usd_root = Path(args.usd_root).resolve()
    site_packages = usd_root / "lib" / f"python{sys.version_info.major}.{sys.version_info.minor}" / "site-packages"
    if site_packages.is_dir():
        sys.path.insert(0, str(site_packages))
    else:
        print(f"probe: missing site-packages under {usd_root}", file=sys.stderr)
        return 2

    plugin_resource = Path(args.plugin_resource_dir).resolve()
    if not plugin_resource.is_dir():
        print(f"probe: missing plugin resource dir {plugin_resource}", file=sys.stderr)
        return 2

    plugin_paths = [str(plugin_resource)]
    if os.environ.get("PXR_PLUGINPATH_NAME"):
        plugin_paths.append(os.environ["PXR_PLUGINPATH_NAME"])
    os.environ["PXR_PLUGINPATH_NAME"] = os.pathsep.join(plugin_paths)

    # Import after configuring PXR_PLUGINPATH_NAME.
    from pxr import Plug, Tf  # noqa: E402

    registry = Plug.Registry()
    plugin = registry.GetPluginWithName(args.plugin_name)
    if plugin is None:
        print(f"probe: plugin '{args.plugin_name}' not found in Plug.Registry", file=sys.stderr)
        names = [p.name for p in registry.GetAllPlugins()]
        print(f"probe: loaded plugin names: {names}", file=sys.stderr)
        return 1

    if not plugin.Load():
        print(f"probe: failed to load plugin library for '{args.plugin_name}'", file=sys.stderr)
        return 1
    if not plugin.isLoaded:
        print(f"probe: plugin '{args.plugin_name}' did not report loaded", file=sys.stderr)
        return 1

    probe_type = Tf.Type.FindByName(args.probe_type)
    if probe_type == Tf.Type.Unknown:
        print(f"probe: TfType '{args.probe_type}' was not registered by plugin load", file=sys.stderr)
        return 1

    print(f"probe: plugin={args.plugin_name} loaded={plugin.isLoaded} type={probe_type.typeName}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

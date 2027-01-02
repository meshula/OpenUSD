#!/usr/bin/env python3
"""usdview host-bridge check for the sample file-video scene.

Run with the live-prefix testusdview:

  PYTHONPATH=$USD_ROOT/lib/python3.13/site-packages \
  DYLD_LIBRARY_PATH=$USD_ROOT/lib \
  PXR_PLUGINPATH_NAME=$USD_ROOT/plugin/usd \
  DYNTEX_HOST_BRIDGE_PLUGIN=hdStDynamicTextures \
  $USD_ROOT/bin/testusdview --testScript scripts/test_video_usdview_host.py \
      testdata/video_storm_sample.usda
"""
import time

from pxr.Usdviewq.qt import QtWidgets


def _process_events():
    for _ in range(10):
        QtWidgets.QApplication.processEvents()


def _colored_pixel_count(image):
    count = 0
    for y in range(0, image.height(), 4):
        for x in range(0, image.width(), 4):
            c = image.pixelColor(x, y)
            if max(c.red(), c.green(), c.blue()) - min(
                    c.red(), c.green(), c.blue()) > 25:
                count += 1
    return count


def testUsdviewInputFunction(appController):
    appController._dataModel.viewSettings.showBBoxes = False
    appController._dataModel.viewSettings.showHUD = False
    _process_events()

    appController.setFrame(0)
    _process_events()
    appController._takeShot("host_frame0.png", waitForConvergence=True)
    frame0 = appController.GrabViewportShot()
    assert _colored_pixel_count(frame0) > 40, (
        "Expected decoded video color patches in frame 0")

    time.sleep(0.2)
    appController.setFrame(8)
    _process_events()
    appController._takeShot("host_frame8.png", waitForConvergence=True)
    frame8 = appController.GrabViewportShot()

    changed = 0
    for y in range(0, frame0.height(), 2):
        for x in range(0, frame0.width(), 2):
            if frame0.pixelColor(x, y) != frame8.pixelColor(x, y):
                changed += 1
    assert changed > 500, (
        "Expected video to advance/change between stage frames 0 and 8, "
        "changed samples=%d" % changed)
    print("HOST_BRIDGE_USDVIEW_OK changed=%d colored=%d" % (
        changed, _colored_pixel_count(frame0)))

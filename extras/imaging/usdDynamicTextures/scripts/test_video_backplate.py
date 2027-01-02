#!/usr/bin/env python3
"""usdview check for a plain RGB UsdGeomBackPlateAPI.image video scene.

Run with the live-prefix testusdview:

  PYTHONPATH=$USD_ROOT/lib/python3.13/site-packages \
  DYLD_LIBRARY_PATH=$USD_ROOT/lib \
  PXR_PLUGINPATH_NAME=$USD_ROOT/plugin/usd \
  DYNTEX_HOST_BRIDGE_PLUGIN=hdStDynamicTextures \
  $USD_ROOT/bin/testusdview --testScript scripts/test_video_backplate.py \
      testdata/backplate_video_sample.usda
"""
import time
from pxr.Usdviewq.qt import QtWidgets
def _pe():
    for _ in range(10): QtWidgets.QApplication.processEvents()
def testUsdviewInputFunction(appController):
    appController._dataModel.viewSettings.showBBoxes = False
    appController._dataModel.viewSettings.showHUD = False
    appController._dataModel.viewSettings.cameraPrim = appController._dataModel.stage.GetPrimAtPath('/World/main_cam')
    _pe()
    appController.setFrame(0); _pe()
    appController._takeShot("bp0.png", waitForConvergence=True)
    im0 = appController.GrabViewportShot()
    time.sleep(0.2)
    appController.setFrame(8); _pe()
    appController._takeShot("bp8.png", waitForConvergence=True)
    im8 = appController.GrabViewportShot()
    changed = 0
    colored = 0
    for y in range(0, im0.height(), 4):
        for x in range(0, im0.width(), 4):
            c = im0.pixelColor(x, y)
            if max(c.red(), c.green(), c.blue()) - min(c.red(), c.green(), c.blue()) > 25:
                colored += 1
            c8 = im8.pixelColor(x, y)
            if (c.red(), c.green(), c.blue()) != (c8.red(), c8.green(), c8.blue()): changed += 1
    assert colored > 40, (
        "Expected decoded video color patches in RGB BackPlateAPI.image")
    assert changed > 100, (
        "Expected video BackPlate to advance between stage frames 0 and 8")
    print("HOST_BRIDGE_BACKPLATE_OK colored=%d changed=%d" % (
        colored, changed))

#!/pxrpythonsubst
#
# Copyright 2026 Pixar
#
# Licensed under the terms set forth in the LICENSE.txt file available at
# https://openusd.org/license.
#

import time

from pxr.Usdviewq.qt import QtWidgets

def _processEvents(appController, iterations=10):
    for _ in range(iterations):
        QtWidgets.QApplication.processEvents()

def _samplePixel(image, xFraction, yFraction):
    width = image.width()
    height = image.height()
    x = max(0, min(width - 1, int(xFraction * width)))
    y = max(0, min(height - 1, int(yFraction * height)))
    color = image.pixelColor(x, y)
    return (color.red(), color.green(), color.blue())

def testUsdviewInputFunction(appController):
    appController._dataModel.viewSettings.showBBoxes = False
    appController._dataModel.viewSettings.showHUD = False
    _processEvents(appController)

    appController.setFrame(1)
    appController._takeShot("frame1.png", waitForConvergence=True)
    frame1 = appController.GrabViewportShot()

    # The card fills most of the view; sample the center of several top bars.
    # Lighting may scale the values, but the bars must remain strongly
    # distinct and include colored bars rather than a uniform/black image.
    samples = [
        _samplePixel(frame1, 0.22, 0.30),
        _samplePixel(frame1, 0.36, 0.30),
        _samplePixel(frame1, 0.50, 0.30),
        _samplePixel(frame1, 0.64, 0.30),
        _samplePixel(frame1, 0.78, 0.30),
    ]
    maxChannelValues = [max(p) for p in samples]
    assert all(v > 32 for v in maxChannelValues), (
        "Expected visible SMPTE bars, got samples %r" % (samples,))
    assert len(set(samples)) >= 3, (
        "Expected distinct color bars, got samples %r" % (samples,))

    # Let wall-clock time advance, then force a new render at another frame.
    # The running timecode overlay must change while the bars stay in place.
    time.sleep(0.25)
    appController.setFrame(2)
    _processEvents(appController)
    appController._takeShot("frame2.png", waitForConvergence=True)
    frame2 = appController.GrabViewportShot()

    changed = False
    for y in range(int(frame1.height() * 0.60),
                   int(frame1.height() * 0.80)):
        for x in range(int(frame1.width() * 0.25),
                       int(frame1.width() * 0.75)):
            if frame1.pixelColor(x, y) != frame2.pixelColor(x, y):
                changed = True
                break
        if changed:
            break
    assert changed, "Expected running timecode overlay to change over time"

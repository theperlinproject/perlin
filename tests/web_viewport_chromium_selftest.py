"""Optional real-browser DOM layout check; requires Playwright and Chromium.
Does not load the engine or require a GPU. Run with PERLIN_CHROMIUM=/path/to/chromium.
"""
import os
import shutil
from pathlib import Path
from playwright.sync_api import sync_playwright

root = Path(__file__).resolve().parents[1]
loader = (root / 'platforms/web/static/perlin-loader.js').read_text()
measure = loader[loader.index('  function canvasViewport('):loader.index('  // Downloads may be blocked')]
css = (root / 'platforms/web/static/perlin.css').read_text()
with sync_playwright() as pw:
    executable = os.environ.get('PERLIN_CHROMIUM') or shutil.which('chromium')
    browser = pw.chromium.launch(executable_path=executable, headless=True)
    try:
        page = browser.new_page(viewport={'width': 1083, 'height': 776}, device_scale_factor=1.25)
        page.set_content('<style>' + css + '</style><canvas id="canvas"></canvas>'
                         '<div id="perlin-downloads"><div>Save screenshot</div></div>')
        page.evaluate('() => {' + measure + '\nwindow.measure = () => canvasViewport(document.getElementById("canvas"), window.devicePixelRatio);}')
        for width, height in [(1083, 776), (748, 776), (1536, 776), (1256, 776), (480, 700), (1920, 1080)]:
            page.set_viewport_size({'width': width, 'height': height})
            result = page.evaluate('''() => {
                const c = document.getElementById('canvas');
                // Stale SDL inline styles and backing size must not affect CSS geometry.
                c.style.width = '1083px'; c.style.height = '776px'; c.width = 1354; c.height = 970;
                return {metrics: measure(), overlay: !!document.getElementById('perlin-downloads').getClientRects().length};
            }''')
            expected = [width, height, int(width * 1.25 + 0.5), int(height * 1.25 + 0.5)]
            assert result['metrics'] == expected, result
            assert result['overlay']
    finally:
        browser.close()
print('Chromium CSS viewport and overlay layout: 6 cases passed (no GPU test)')

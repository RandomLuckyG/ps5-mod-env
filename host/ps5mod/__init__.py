"""ps5mod - host-side library for the ps5_mod_env daemon.

    from ps5mod import PS5Client
    c = PS5Client("<PS5_IP>", api_key="<PIN>")
    c.request_json("GET", "/capabilities")
"""

from .client import PS5Client
from .screenshot import convert_screenshot
from .sprx_audit import verify_sprx

__version__ = "1.3.2"   # the version of the whole project, same as src/common.hpp (a test compares them)
__all__ = ["PS5Client", "convert_screenshot", "verify_sprx", "__version__"]

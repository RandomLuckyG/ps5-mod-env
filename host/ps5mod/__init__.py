"""ps5mod - host-side library for the ps5_mod_env daemon.

    from ps5mod import PS5Client
    c = PS5Client("<PS5_IP>", api_key="<PIN>")
    c.request_json("GET", "/capabilities")
"""

from .client import PS5Client
from .screenshot import convert_screenshot
from .sprx_audit import verify_sprx

__version__ = "0.1.0"
__all__ = ["PS5Client", "convert_screenshot", "verify_sprx", "__version__"]

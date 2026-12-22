"""Host-side patch porting between two versions of the same executable. See xmlpatch.py for the safety rules."""
from .matcher import NewIndex, port_site
from .xmlpatch import port_xml

__all__ = ["NewIndex", "port_site", "port_xml"]

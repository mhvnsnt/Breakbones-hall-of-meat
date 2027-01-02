"""PsgInspect - visual + CLI inspector for Skate 3 RW4 PSG (PS3) / RX2 (Xbox360) arena files.

Standalone. Ports the authoritative parse logic from ChallengeEditor/Psg/PsgReader.cs
and maps object bytes back to named pegasus struct fields, then renders the object
graph (dictionary, type registry, subreferences, encoded pointers) as a node flow.
"""

__version__ = "0.1.0"

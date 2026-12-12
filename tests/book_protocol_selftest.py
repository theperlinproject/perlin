"""Ensure every supported Bedrock book-edit schema carries the shared editor operations."""
import json
from pathlib import Path

root = Path(__file__).resolve().parents[1]
current = root / "tools/protogen/specs/bedrock-1.26.70.json"
profiles = [current, *sorted((root / "tools/protogen/specs/legacy").glob("bedrock-*.json"))]
expected = {
    "replace_page": ["page_number", "text", "photo_name"],
    "add_page": ["page_number", "text", "photo_name"],
    "delete_page": ["page_number"],
    "swap_pages": ["page1", "page2"],
    "sign": ["title", "author", "xuid"],
}
reference = json.loads(current.read_text())["types"]["packet_book_edit"]
for profile in profiles:
    data = json.loads(profile.read_text())["types"]["packet_book_edit"]
    assert data == reference, f"Book wire schema changed for {profile.name}; adapt the book bridge"
    fields = data[1]
    assert fields[0] == {"name": "inventory_slot", "type": "zigzag32"}
    assert list(fields[1]["type"][1]["mappings"].values()) == list(expected)
    variants = fields[2]["type"][1]["fields"]
    assert {key: [field["name"] for field in value[1]] for key, value in variants.items()} == expected
print(f"book_protocol_selftest: {len(profiles)} protocol profiles, all five edit operations compatible")

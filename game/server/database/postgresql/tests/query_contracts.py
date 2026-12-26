"""Read the server's fixed SQL and bindings for the live libpq contract test.

This is intentionally specific to getSQL/bindParameters/bindColumns and the
generated switch(mode) convention. Unknown call shapes fail the test. Scope
excludes operator-provided TaskAnySQL and the unreferenced pre-272 skill and
preload queries, whose packages no longer exist in either database.
"""
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[5]
SERVER = ROOT / "engine/server"
GAME = ROOT / "game/server/application/SwgDatabaseServer/src/shared"
DIRECTORIES = (SERVER / "application/LoginServer", SERVER / "application/StationPlayersCollector",
               SERVER / "library/serverDatabase", ROOT / "engine/shared/library/sharedDatabaseInterface/src", GAME)

EXCLUDED = {("TaskAnySQL.cpp", "AnyQuery"), ("PreloadListQuery.cpp", "PreloadListQuery"),
            ("SkillQuery.cpp", "SkillQuery"), ("SkillQuery.cpp", "GetAllSkills")}

# The remaining C++ members match their SQL columns after removing the row
# prefix and normalizing m_memberName and member_name. Multi-column outputs
# must also occur in the right order, even when their types are identical.
ALIASES = {
    "bio": "biography", "characterId": "character_object", "characterName": "uc_character_name",
    "character_create_time": "create_time", "character_id": "character_object",
    "character_last_login_time": "last_login_time", "character_station_id": "station_id",
    "cluster_id": "id", "cluster_name": "name", "container_id": "container",
    "displayName": "object_name", "itemId": "object_id", "itemName": "name_string_text",
    "itemTable": "name_string_table", "itemTemplateId": "object_template_id",
    "locationString": "location_name", "m_structure_id": "object_id", "m_vendor_id": "object_id",
    "m_vendor_name": "object_name", "maxCharacterPerAccount": "account_limit",
    "name_id": "id", "num_open_slots": "remaining_slots", "object_template": "object_template_id",
    "packed_data": "data", "script_name": "script",
}
BY_QUERY = {
    "loader_get_character_name_list": {"character_name": "uc_character_name"},
    "loader_get_characters": {"object_id": "character_object", "character_name": "object_name"},
    "loader_load_location": {"index": "sequence_number"},
    "loader_load_scripts": {"index": "sequence_no"},
    "loader_load_messages": {"object_id": "target"},
    "login_get_avatar_list": {"object_template_id": "template_id"},
}


def methods(source, method):
    return dict(re.findall(r'\b(\w+)::' + method + r'\s*\([^{};]*\)\s*(?:const\s*)?\{(.*?)\n\}', source, re.S))


def assignments(body):
    for match in re.finditer(r'\bsql\s*=\s*((?:[^";]|"[^"]*")+);', body):
        literals = re.findall(r'"([^"]*)"', match[1])
        if "?" in match[1] and "PROTOCOL_POSTGRESQL" in match[1]:
            literals = literals[:1]
        statement = "".join(literals)
        cases = re.findall(r'case\s+(mode_\w+)', body[:match.start()])
        yield statement, cases[-1] if cases else None


def column_names(body, routine):
    names = []
    for column in re.findall(r'\bbindCol\s*\((.*?)\)', body):
        member = column.split('.')[-1].strip()
        # Allow the regular member name too, e.g. cluster_id can mean
        # cluster_list.id or the cluster_id of a character.
        alias = BY_QUERY.get(routine, {}).get(member, ALIASES.get(member, member))
        names.append(member + "|" + alias)
    return names


def cases(path):
    source = re.sub(r'(?m)//.*?$|/\*[\s\S]*?\*/', '', path.read_text(encoding="utf8", errors="replace"))
    if "getSQL" not in source:
        return
    # Account for definitions separately from the parser. Losing one query
    # must fail even if adding new queries elsewhere keeps the total high.
    expected = len(re.findall(r'\bgetSQL\s*\([^;{}]*\)[^;{}]*\{', source))
    definitions = methods(source, "getSQL")
    covered = len(definitions)
    params = methods(source, "bindParameters")
    columns = methods(source, "bindColumns")
    modes = methods(source, "getExecutionMode")
    for name, body in definitions.items():
        if (path.name, name) in EXCLUDED:
            continue
        if "PROTOCOL_POSTGRESQL" in body:
            body = body.split("return;")[0]
        if "PROTOCOL_ODBC" in body:
            body = body.split("else")[-1]
        statements = list(assignments(body))
        if not statements:
            raise ValueError("No SQL in {}:{}".format(path, name))
        for statement, mode in statements:
            routine = re.search(r'(\w+)\.(\w+)', statement)
            key = "_".join(routine.groups()).lower() if routine else ""
            base = "GetAllObjectVariables" if name == "GetObjectVariableOverrides" else name
            cursor = "MODE_PLSQL_REFCURSOR" in modes.get(base, "")
            output = columns.get(base, "")
            if "PROTOCOL_ODBC" in output:
                output = ""
            inputs = params.get(name, params.get("GenericObjectVariableQuery", ""))
            if mode and "switch" in inputs:
                inputs = re.split(r'case\s+' + mode + r'\s*:', inputs)[1].split("break;")[0]
            slots = re.findall(r'\bbindParameter\s*\((.*?)\)', inputs)
            if name == "MoveToPlayerQuery" and "m_useDatapad" in inputs and key != "admin_move_to_player_datapad":
                slots.remove("max_depth")
            yield name, statement, len(slots), cursor, column_names(output, key)

    # Two local classes define their methods inline.
    for name, body in re.findall(r'class (\w+)[^;{]*: public DB::Query\s*\{(.*?)\n\s*\};', source, re.S):
        match = re.search(r'\bgetSQL\([^;{]+\)\s*override\s*\{(.*?)\n\s*\}', body, re.S)
        if match:
            covered += 1
            statements = list(assignments(match[1]))
            if not statements:
                raise ValueError("No inline SQL in {}:{}".format(path, name))
            for statement, _ in statements:
                count = 0 if statement.startswith("delete ") else len(re.findall(r'\bbindParameter\(', body))
                yield name, statement, count, False, column_names(body, "")

    if covered != expected:
        raise ValueError("Parsed {} of {} getSQL definitions in {}".format(covered, expected, path))


def contracts():
    paths = []
    for folder in DIRECTORIES:
        if not folder.is_dir():
            raise ValueError("Missing server source directory {}".format(folder))
        paths.extend(p for p in sorted(folder.rglob("*")) if p.suffix in (".cpp", ".h"))
    paths.append(GAME / "generated/ObjectQueries_cpp.template")
    lines = []
    for path in paths:
        for name, statement, count, cursor, fields in cases(path):
            if not statement or (cursor and not fields):
                raise ValueError("Missing SQL or result bindings in {}:{}".format(path, name))
            lines.append("{}:{}\t{}\t{}\t{}\t{}\n".format(
                path.name, name, count, int(cursor), ",".join(fields), " ".join(statement.split())))
    return "".join(lines)


if __name__ == "__main__":
    print(contracts(), end="")

Import("env")

# SARI uses only LGFX software drawing. Do not compile/link
# its independent ESP32-S3 RGB peripheral implementation (IDF 5 incompatible).
def software_only(build_env, node):
    path = str(node).replace("\\", "/")
    if "/LovyanGFX/" in path and path.endswith((
        "/esp32s3/Bus_RGB.cpp", "/esp32s3/Panel_RGB.cpp"
    )):
        return None
    return node

env.AddBuildMiddleware(software_only)

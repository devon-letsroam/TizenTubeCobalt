# Extract the production shader bodies, leaving the probes to inject their own version and flags.
import pathlib,re,sys
text=pathlib.Path(sys.argv[1]).read_text()
for name in ("VERTEX","FRAGMENT"):
    shader, = re.findall('const val '+name+' = """#version 300 es\n(.*?)"""',text,re.S)
    print(f'const char* {name}=R"GLSL({shader})GLSL";')

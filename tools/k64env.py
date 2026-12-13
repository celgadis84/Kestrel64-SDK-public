"""Optional local defaults for the tools: reads KEY=VALUE lines from <sdk>/*/local_paths.env (or
<sdk>/local_paths.env) and sets the keys that are not already in the environment.
Priority: environment variable > local file > PATH lookup / error in the tool."""
import glob, os

def load():
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    for f in [os.path.join(root, 'local_paths.env')] + sorted(glob.glob(os.path.join(root, '*', 'local_paths.env'))):
        if not os.path.isfile(f):
            continue
        for ln in open(f, encoding='utf-8'):
            ln = ln.strip()
            if ln and not ln.startswith('#') and '=' in ln:
                k, v = ln.split('=', 1)
                os.environ.setdefault(k.strip(), v.strip())

load()

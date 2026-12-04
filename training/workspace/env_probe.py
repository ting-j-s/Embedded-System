import sys, platform
print("OS:", platform.system(), platform.release())
print("Python:", f"{sys.version_info.major}.{sys.version_info.minor}.{sys.version_info.micro}")
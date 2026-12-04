# 便捷入口：所有命令都只是调用 scripts/ 下的 Python 脚本，没有 make 的同学直接运行脚本即可。
PY ?= python3

.PHONY: setup test check final devlog clean

setup:
	$(PY) scripts/setup_course.py

test:
	$(PY) scripts/run_tests.py

check:
	$(PY) scripts/check_all.py

final:
	$(PY) scripts/check_all.py --final

devlog:
	$(PY) scripts/new_devlog.py

clean:
	rm -rf build

# pytest settings for engine/tests (tools/qa.py's python layer runs `python -m pytest tests` from engine/).
#
# test_native_tests.py is visy's runner for the native test exes: it calls tools/agent/build.py (not in this tree) and
# puts a mingw64 PATH first. Here the native tests are built by `ninja -C out/gpu seamless-tests` and run by ctest
# (qa.py's native layer), so that file stays as it came from visy and is not collected.
collect_ignore = ['test_native_tests.py']

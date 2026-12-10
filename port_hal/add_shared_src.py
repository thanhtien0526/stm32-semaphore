Import("env")
import os

repo_root = os.path.abspath(os.path.join(env["PROJECT_DIR"], ".."))
env.BuildSources(os.path.join("$BUILD_DIR", "shared_core"), os.path.join(repo_root, "core"))
env.BuildSources(os.path.join("$BUILD_DIR", "shared_app"), os.path.join(repo_root, "app"))
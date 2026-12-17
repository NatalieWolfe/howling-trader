load("@rules_shell//shell:sh_binary.bzl", "sh_binary")
load("@rules_shell//shell:sh_test.bzl", "sh_test")
load("//infrastructure:multirun.bzl", "multirun")

package_group(
    name = "visibility",
    packages = ["//infrastructure/..."],
)

exports_files([
    "Caddyfile",
    "bao/config.hcl",
    "caddy/Dockerfile",
    "containers.bzl",
    "docker-compose.yml",
    "env-file.sh",
    "multirun.bzl",
])

sh_binary(
    name = "compose-up",
    srcs = ["local-up.sh"],
    data = [
        "Caddyfile",
        "bao/config.hcl",
        "caddy/Dockerfile",
        "docker-compose.yml",
        "//grafana:dashboards",
        "//grafana:provisioning",
    ],
)

sh_binary(
    name = "compose-deploy",
    srcs = ["deploy.sh"],
    data = [
        "Caddyfile",
        "bao-bootstrap.sh",
        "bao/config.hcl",
        "caddy/Dockerfile",
        "docker-compose.yml",
        "env-file.sh",
        "//grafana:dashboards",
        "//grafana:provisioning",
    ],
)

sh_test(
    name = "env_file_test",
    size = "small",
    srcs = ["env_file_test.sh"],
    data = ["env-file.sh"],
)

sh_binary(
    name = "compose-run",
    srcs = ["local-run.sh"],
    data = [
        "Caddyfile",
        "bao/config.hcl",
        "caddy/Dockerfile",
        "docker-compose.yml",
        "//grafana:dashboards",
        "//grafana:provisioning",
    ],
)

sh_binary(
    name = "compose-restart",
    srcs = ["local-restart.sh"],
    data = [
        "docker-compose.yml",
    ],
)

sh_binary(
    name = "local-down",
    srcs = ["local-down.sh"],
    data = [
        "docker-compose.yml",
    ],
)

_SERVICE_IMAGES = [
    "//services/db:schema_upgrade_image_load",
    "//services/oauth:auth_refresh_image_load",
    "//services/oauth:server_image_load",
    "//services/reader_mcp:server_image_load",
    "//services/simulation:server_image_load",
]

multirun(
    name = "load-service-images",
    # parallel = True,
    commands = _SERVICE_IMAGES,
)

multirun(
    name = "load-images",
    # parallel = True,
    commands = _SERVICE_IMAGES + [
        "//howling_tools:execute_image_load",
    ],
)

multirun(
    name = "services-up",
    args = [
        "-d",
        "auth_service",
        "gateway",
        "grafana",
        "reader_mcp",
        "simulation_service",
    ],
    commands = [
        ":load-service-images",
        ":compose-up",
    ],
)

multirun(
    name = "auth-refresh",
    args = [
        "auth_refresh",
    ],
    commands = [
        "//services/oauth:auth_refresh_image_load",
        ":compose-run",
    ],
)

multirun(
    name = "deploy",
    commands = [
        ":load-images",
        ":compose-deploy",
    ],
)

multirun(
    name = "local-up",
    commands = [
        ":load-images",
        ":compose-up",
    ],
)

multirun(
    name = "local-restart",
    commands = [
        ":load-images",
        ":compose-restart",
    ],
)

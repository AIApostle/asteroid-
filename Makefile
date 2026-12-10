.PHONY: mujoco

mujoco:
	@test -f "$(HOME)/qnx800/qnxsdp-env.sh" || { \
		printf 'QNX SDP environment not found at %s\n' "$(HOME)/qnx800/qnxsdp-env.sh"; \
		exit 1; \
	}
	@bash -c 'source "$$HOME/qnx800/qnxsdp-env.sh" && uv run --project tools/asteroid-cli asteroid test mujoco'

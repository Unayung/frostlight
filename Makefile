.PHONY: frostlight check
frostlight:
	cargo build --release --locked
	cp "$${CARGO_TARGET_DIR:-target}/release/frostlight" frostlight.new
	mv -f frostlight.new frostlight

check: frostlight
	./frostlight --test
	SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy cargo test --locked

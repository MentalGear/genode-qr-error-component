MIRROR_FROM_REP_DIR := include/qr_gfx src/lib/qr_gfx lib/mk/qr_gfx.mk

content: $(MIRROR_FROM_REP_DIR) LICENSE

$(MIRROR_FROM_REP_DIR):
	$(mirror_from_rep_dir)

LICENSE:
	cp $(GENODE_DIR)/LICENSE $@

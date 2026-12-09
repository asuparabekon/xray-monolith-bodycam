#pragma once

class CHudInitializer {
public:
	enum { SvpWeapon = 3 };
	CHudInitializer(bool setup);
	CHudInitializer(int setup);
	~CHudInitializer();

	void SetHudMode();
	void SetCamMode();
	void SetSvpHudMode();
	void SetDefaultMode();
private:
	void set(int);
	bool restore_hud_eye();
	int b_auto_setup;
	Fmatrix mView_saved;
	Fmatrix mProject_saved;
	Fmatrix mFullTransform_saved;
	Fmatrix mInvView_saved;
	Fmatrix mInvProject_saved;
	Fvector camera_position_saved;
	Fvector hud_camera_position_saved;
	bool hud_eye_saved = false;
	bool hud_frame_active_saved = false;
};

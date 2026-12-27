#pragma once

struct ExtractionOptions
{
	//! Path to the game root directory.
	fs::path gamePath;

	//! Path to the output directory.
	fs::path outputPath;

	//! Extract Whiplash/GameSDK and Whiplash/Localization instead of the campaign tree.
	bool mooncrash = false;
};

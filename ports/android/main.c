/**
 *    Name:        main.c
 *    Description: the game on Android, built for the Arcade1Up Ridge Racer cabinet (32-bit ARM, 4 Cortex-A53, a
 *                 1280x960 panel, a wheel and two pedals): OpenGL ES shows player 1's screen, OpenSL ES plays the
 *                 sound and keeps the pace, the cabinet's own devices give the controls, around the same game and
 *                 board the headless runs check
 *
 *    license:BSD-3-Clause
 *
 *    The game (src/) and the board (runtime/) run as they are, as in ports/sdl2: this file only wraps them, on the
 *    thread NativeActivity's glue gives it. Where the board has its hooks the port does its part: at VBLANK the
 *    video draws the frame (on four threads, a band of rows each: s32_video_parallel) and the port shows it; when
 *    the board reads the controls the port hands it the cabinet's; when the game finishes a frame the port queues
 *    its sound and waits until the sound card has played all but a few frames of it, so the game keeps the sound
 *    card's time (60 frames a second; the panel's 63.65 Hz shows about one frame in sixteen twice).
 *
 *    The game's assets are in the APK (ports/android/build.sh puts them there from the player's ROM set); the
 *    first start, and the first after an APK with other assets, copies them into the app's own folder, where
 *    the game reads them as files. The EEPROM, the bookkeeping and the pedals' travel are kept there too.
 *
 *    The cabinet's controls (Arcade1Up Ridge Racer: RidgeRacer/CABINET_NOTES.md):
 *      /dev/umidokey3, 4 bytes a read: brake, gas (255 at rest, lower pressed), wheel (0 left, 128 centre, 255
 *      right), 0. /dev/umidokey: player 1's buttons, a 16-bit little-endian word. Only an app whose targetSdk is
 *      25 or lower may read them (SELinux's untrusted_app_25), hence the manifest's.
 *        wheel, gas, brake          the wheel, gas and brake
 *        shifter up, down           shift up, shift down
 *        START                      start                LIVE        a coin
 *        VIEW                       DJ (the music)
 *        VIEW + LIVE, 2 s           test (the operator's menu; its own controls then: shifter and START)
 *        START + LIVE, 1 s          quit (back to the launcher)
 *    The input device umidokey2, which repeats the wheel and the pedals as key presses, is ignored altogether.
 *    Elsewhere (no such devices), a keyboard or a game controller: as ports/sdl2 has them, and Back quits.
 *
 *    Intent extras (strings), all optional: region "world" (the default: OUTRUNNERS EUROPA, km/h), "usa" (mph, a
 *    screen before the title, 24 credits) or "japan" (a warning typed out at power on, the texts in Japanese), when
 *    the APK has its data (the ROM set had its chips: tools/regions), with its own EEPROM and bookkeeping; screen "left" (the default: player 1's), "right" or "both"; filter
 *    "sharp" (the default: whole pixels, smoothed at their edges), "smooth" or "nearest"; stats "1" to log the
 *    frame rate and the time each part of a frame takes (logcat -s OutRunners).
 *    The game's own settings (its test mode's), each kept in its EEPROM from then on; strings, ints or booleans:
 *    difficulty 1-8 (GAME DIFFICULTY, 1 the easiest), time -5 to 5 (TIME DIFFICULTY of every stage, in seconds:
 *    more is more time), free_play (or freeplay) 1 or 0 (0: one coin one credit), attract_sound 1 or 0 (ADVERTISE SOUND;
 *    on in a new EEPROM, where the game's default is off).
 *    For tests: script, a control script (runtime/include/s32/script.h, tests/controls) the game plays instead of the
 *    controls, from a blank EEPROM and sound RAM it does not keep, and quits at its end; video_hashes, a file the hash
 *    of each frame's two screens goes in, as ports/headless writes it (draw both: screen "both").
 */
#define _GNU_SOURCE    /* (cpu_set_t, sched_setaffinity) */
#include "s32/machine.h"
#include "s32/program.h"
#include "s32/script.h"
#include "s32/video.h"
#include "sound/output.h"
#include "game/assets.h"
#include "settings.h"
#include "game/region.h"

#include <android/asset_manager.h>
#include <android/log.h>
#include <android/native_activity.h>
#include <android_native_app_glue.h>

#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <SLES/OpenSLES.h>
#include <SLES/OpenSLES_Android.h>

#include <errno.h>
#include <fcntl.h>
#include <linux/futex.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#define TAG                 "OutRunners"
#define LOG(...)            __android_log_print(ANDROID_LOG_INFO, TAG, __VA_ARGS__)
#define PLAYERS             2
#define WHEEL_LEFT          0x10       /* the wheel's travel, as MAME has it */
#define WHEEL_CENTRE        0x80
#define WHEEL_RIGHT         0xf0
#define WHEEL_TURN          6          /* the keyboard's: a frame, while a key holds it */
#define WHEEL_RETURN        8
#define PEDAL_PRESS         0x20
#define PEDAL_LIFT          0x30
#define STICK_DEAD_ZONE     0.12f
#define BACKUP_RAM_START    0x1f00     /* what the game keeps of the sound board's RAM: 701F00-701FF9 */
#define BACKUP_RAM_SIZE     0xfa

/* the cabinet's buttons in /dev/umidokey (player 1's word) */
#define RAW_START           0x0020
#define RAW_SHIFT_UP        0x0040
#define RAW_VIEW            0x0080
#define RAW_LIVE            0x0200
#define RAW_SHIFT_DOWN      0x4000
#define PEDAL_REST          255
#define PEDAL_DEAD          6          /* raw units of travel that are still at rest */
#define PEDAL_FLOOR_FIRST   96         /* the fully pressed value until a lower one is seen */
#define QUIT_FRAMES         60         /* START + LIVE held this long */
#define TEST_FRAMES         120        /* VIEW + LIVE held this long */

#define OUTPUT_RATE         48000      /* the cabinet's sound card: the sampler's 44643 is taken to it here */
#define OUTPUT_PERIOD       480        /* frames an OpenSL buffer: 10 ms */
#define OUTPUT_BUFFERS      2
#define RING_FRAMES         16384      /* stereo frames */
#define RING_TARGET         3200       /* the game waits while more than this is queued: 67 ms */

#define VIDEO_PARTS         4          /* the threads that draw a frame, this one among them */

static struct android_app *app;
static bool cabinet;                   /* the cabinet's devices could be read */
static bool stats;
static bool quitting;
static int shown_screens = 1;          /* bits: 1 left, 2 right */
static char saves[512];
static s32_script *script;
static launch_settings wanted_settings = { -1, -99, -1, -1 };
static bool settings_after_boot;     /* the EEPROM's settings were bad: they go in once the game repaired them */
static FILE *video_hashes;

/* ---- small things ---- */

static double now_seconds(void)
{
	struct timespec time;

	clock_gettime(CLOCK_MONOTONIC, &time);
	return (double)time.tv_sec + (double)time.tv_nsec / 1e9;
}

static int clamp(int value, int low, int high)
{
	return value < low ? low : (value > high ? high : value);
}

static void pin_to_core(int core)
{
	cpu_set_t set;

	CPU_ZERO(&set);
	CPU_SET(core, &set);
	if (sched_setaffinity(0, sizeof(set), &set) != 0)
		LOG("Could not pin a thread to core %d: %s", core, strerror(errno));
}

/* An intent extra (a string), or NULL: OutRunnersActivity.option(name) */
static char *intent_option(const char *name)
{
	JavaVM *vm = app->activity->vm;
	JNIEnv *env;
	char *value = NULL;

	if ((*vm)->AttachCurrentThread(vm, &env, NULL) != JNI_OK)
		return NULL;
	{
		jobject activity = app->activity->clazz;
		jclass type = (*env)->GetObjectClass(env, activity);
		jmethodID method = (*env)->GetMethodID(env, type, "option", "(Ljava/lang/String;)Ljava/lang/String;");
		jstring key = (*env)->NewStringUTF(env, name);
		jstring result = method ? (jstring)(*env)->CallObjectMethod(env, activity, method, key) : NULL;

		if ((*env)->ExceptionCheck(env))
			(*env)->ExceptionClear(env);
		if (result)
		{
			const char *chars = (*env)->GetStringUTFChars(env, result, NULL);

			value = strdup(chars);
			(*env)->ReleaseStringUTFChars(env, result, chars);
		}
	}
	(*vm)->DetachCurrentThread(vm);
	return value;
}

/* ---- the assets: from the APK into the app's folder ---- */

static char *asset_text(AAssetManager *manager, const char *name)
{
	AAsset *asset = AAssetManager_open(manager, name, AASSET_MODE_BUFFER);
	char *text;
	off_t size;

	if (!asset)
		return NULL;
	size = AAsset_getLength(asset);
	text = malloc((size_t)size + 1);
	if (text)
	{
		memcpy(text, AAsset_getBuffer(asset), (size_t)size);
		text[size] = '\0';
	}
	AAsset_close(asset);
	return text;
}

static char *file_text(const char *path)
{
	FILE *input = fopen(path, "rb");
	char *text = NULL;
	long size;

	if (!input)
		return NULL;
	if (fseek(input, 0, SEEK_END) == 0 && (size = ftell(input)) >= 0 && fseek(input, 0, SEEK_SET) == 0
		&& (text = malloc((size_t)size + 1)) != NULL)
	{
		text[fread(text, 1, (size_t)size, input)] = '\0';
	}
	fclose(input);
	return text;
}

static void make_folders(const char *path)
{
	char folder[1024];

	snprintf(folder, sizeof(folder), "%s", path);
	for (char *at = folder + 1; *at; at++)
		if (*at == '/')
		{
			*at = '\0';
			mkdir(folder, 0700);
			*at = '/';
		}
}

/* The APK's assets (orunners/, listed in orunners/files.txt, their stamp in orunners/stamp.txt) into
   'folder' unless the copy there has the same stamp. NULL, or what went wrong */
static const char *copy_assets(const char *folder)
{
	AAssetManager *manager = app->activity->assetManager;
	char path[1024], stamp_path[1024];
	char *stamp = asset_text(manager, "orunners/stamp.txt");
	char *list, *kept;
	const char *problem = NULL;

	if (!stamp)
		return "The APK has no assets: build it with the ROM set (ports/android/build.sh).";
	snprintf(stamp_path, sizeof(stamp_path), "%s/stamp.txt", folder);
	kept = file_text(stamp_path);
	if (kept && strcmp(kept, stamp) == 0)
	{
		free(kept);
		free(stamp);
		return NULL;
	}
	free(kept);
	LOG("Copying the assets into %s", folder);
	unlink(stamp_path);
	list = asset_text(manager, "orunners/files.txt");
	if (!list)
		problem = "The APK's list of assets is missing.";
	for (char *line = list ? strtok(list, "\n") : NULL; line && !problem; line = strtok(NULL, "\n"))
	{
		char name[1024];
		AAsset *asset;
		FILE *output;

		if (!*line)
			continue;
		snprintf(name, sizeof(name), "orunners/%s", line);
		snprintf(path, sizeof(path), "%s/%s", folder, line);
		make_folders(path);
		asset = AAssetManager_open(manager, name, AASSET_MODE_STREAMING);
		output = fopen(path, "wb");
		if (!asset || !output)
			problem = "An asset could not be copied.";
		else
		{
			char buffer[65536];
			int count;

			while ((count = AAsset_read(asset, buffer, sizeof(buffer))) > 0)
				if (fwrite(buffer, 1, (size_t)count, output) != (size_t)count)
				{
					problem = "The assets could not be written: is the storage full?";
					break;
				}
		}
		if (asset)
			AAsset_close(asset);
		if (output)
			fclose(output);
	}
	free(list);
	if (!problem)
	{
		FILE *output = fopen(stamp_path, "wb");

		if (output)
		{
			fputs(stamp, output);
			fclose(output);
		}
	}
	free(stamp);
	return problem;
}

/* ---- what the board keeps with the power off (as ports/sdl2 keeps it) ---- */

static char eeprom_path[600];
static char backup_ram_path[600];
static uint8_t backup_ram_saved[BACKUP_RAM_SIZE];

static void save_eeprom(void)
{
	uint8_t bytes[S32_EEPROM_WORDS * 2];
	FILE *output;

	if (!s32_board.eeprom.dirty || !(output = fopen(eeprom_path, "wb")))
		return;
	for (int word = 0; word < S32_EEPROM_WORDS; word++)
	{
		bytes[word * 2] = (uint8_t)s32_board.eeprom.data[word];
		bytes[word * 2 + 1] = (uint8_t)(s32_board.eeprom.data[word] >> 8);
	}
	fwrite(bytes, 1, sizeof(bytes), output);
	fclose(output);
	s32_board.eeprom.dirty = false;
}

static void load_eeprom(void)
{
	FILE *input = fopen(eeprom_path, "rb");
	uint8_t bytes[S32_EEPROM_WORDS * 2];

	if (!input)
		return;
	if (fread(bytes, 1, sizeof(bytes), input) == sizeof(bytes))
		for (int word = 0; word < S32_EEPROM_WORDS; word++)
			s32_board.eeprom.data[word] = (uint16_t)(bytes[word * 2] | bytes[word * 2 + 1] << 8);
	fclose(input);
}

static void save_backup_ram(void)
{
	const uint8_t *kept = &s32_board.shared_ram[BACKUP_RAM_START];
	uint8_t bytes[BACKUP_RAM_SIZE];
	uint16_t halfword;
	FILE *output;

	if (memcmp(kept, backup_ram_saved, BACKUP_RAM_SIZE) == 0 || !(output = fopen(backup_ram_path, "wb")))
		return;
	for (int at = 0; at < BACKUP_RAM_SIZE; at += 2)
	{
		memcpy(&halfword, &kept[at], sizeof(halfword));
		bytes[at] = (uint8_t)halfword;
		bytes[at + 1] = (uint8_t)(halfword >> 8);
	}
	if (fwrite(bytes, 1, BACKUP_RAM_SIZE, output) == BACKUP_RAM_SIZE)
		memcpy(backup_ram_saved, kept, BACKUP_RAM_SIZE);
	fclose(output);
}

static void load_backup_ram(void)
{
	FILE *input = fopen(backup_ram_path, "rb");
	uint8_t *kept = &s32_board.shared_ram[BACKUP_RAM_START];
	uint8_t bytes[BACKUP_RAM_SIZE];

	if (!input)
		return;
	if (fread(bytes, 1, sizeof(bytes), input) == sizeof(bytes))
	{
		for (int at = 0; at < BACKUP_RAM_SIZE; at += 2)
		{
			const uint16_t halfword = (uint16_t)(bytes[at] | bytes[at + 1] << 8);
			memcpy(&kept[at], &halfword, sizeof(halfword));
		}
		memcpy(backup_ram_saved, kept, BACKUP_RAM_SIZE);
	}
	fclose(input);
}

/* ---- the video's threads: a band of rows each (s32_video_parallel) ---- */

static pthread_t workers[VIDEO_PARTS - 1];
static void (*_Atomic work_task)(int part, int parts);
static atomic_uint work_generation;    /* a futex: raised for each task */
static atomic_int work_left;           /* parts not yet done */

static void futex_wait(atomic_uint *word, unsigned value)
{
	syscall(SYS_futex, word, FUTEX_WAIT_PRIVATE, value, NULL, NULL, 0);
}

static void futex_wake_all(atomic_uint *word)
{
	syscall(SYS_futex, word, FUTEX_WAKE_PRIVATE, INT32_MAX, NULL, NULL, 0);
}

static void *video_worker(void *parameter)
{
	const int part = (int)(intptr_t)parameter;
	unsigned seen = 0;

	pin_to_core(part);    /* (cores 1-3; the game's thread is on core 0) */
	for (;;)
	{
		unsigned generation;
		int spins = 0;

		/* a short spin first: the two tasks of a frame come a few milliseconds apart */
		while ((generation = atomic_load_explicit(&work_generation, memory_order_acquire)) == seen)
		{
			if (++spins < 2000)
				continue;
			futex_wait(&work_generation, seen);
			spins = 0;
		}
		seen = generation;
		atomic_load_explicit(&work_task, memory_order_acquire)(part, VIDEO_PARTS);
		atomic_fetch_sub_explicit(&work_left, 1, memory_order_acq_rel);
	}
	return NULL;
}

static void run_video_parts(void (*task)(int part, int parts))
{
	atomic_store_explicit(&work_left, VIDEO_PARTS - 1, memory_order_relaxed);
	atomic_store_explicit(&work_task, task, memory_order_relaxed);
	atomic_fetch_add_explicit(&work_generation, 1, memory_order_release);
	futex_wake_all(&work_generation);
	task(0, VIDEO_PARTS);
	while (atomic_load_explicit(&work_left, memory_order_acquire) > 0)
		;    /* (the other bands take as long as this one) */
}

static void start_video_workers(void)
{
	for (int part = 1; part < VIDEO_PARTS; part++)
		if (pthread_create(&workers[part - 1], NULL, video_worker, (void *)(intptr_t)part) != 0)
		{
			LOG("No video threads: the frame is drawn on one");
			return;
		}
	s32_video_parallel = run_video_parts;
}

/* ---- the picture ---- */

static EGLDisplay display = EGL_NO_DISPLAY;
static EGLSurface surface = EGL_NO_SURFACE;
static EGLContext context = EGL_NO_CONTEXT;
static EGLConfig config;
static GLuint program, texture;
static GLint size_uniform, prescale_uniform;
static int surface_width, surface_height;
static enum { FILTER_SHARP, FILTER_SMOOTH, FILTER_NEAREST } filter = FILTER_SHARP;

/* The frame is 0x00RRGGBB, a word a pixel: bytes B G R 0 in memory, so the texture's red is the blue */
static const char vertex_shader[] =
	"attribute vec2 place;\n"
	"attribute vec2 source;\n"
	"varying vec2 texel;\n"
	"void main() { gl_Position = vec4(place, 0.0, 1.0); texel = source; }\n";
static const char fragment_shader[] =
	"precision mediump float;\n"
	"uniform sampler2D frame;\n"
	"uniform vec2 size;\n"            /* the texture's, in pixels */
	"uniform vec2 prescale;\n"        /* the whole times each pixel is drawn: 1 smooths all of it */
	"varying vec2 texel;\n"           /* in pixels */
	"void main() {\n"
	"  vec2 whole = floor(texel);\n"
	"  vec2 from_centre = fract(texel) - 0.5;\n"
	"  vec2 range = 0.5 - 0.5 / prescale;\n"
	"  vec2 at = whole + (from_centre - clamp(from_centre, -range, range)) * prescale + 0.5;\n"
	"  gl_FragColor = vec4(texture2D(frame, at / size).bgr, 1.0);\n"
	"}\n";

static GLuint compile(GLenum type, const char *text)
{
	GLuint shader = glCreateShader(type);
	GLint done = 0;

	glShaderSource(shader, 1, &text, NULL);
	glCompileShader(shader);
	glGetShaderiv(shader, GL_COMPILE_STATUS, &done);
	if (!done)
	{
		char log[512];

		glGetShaderInfoLog(shader, sizeof(log), NULL, log);
		LOG("A shader did not compile: %s", log);
	}
	return shader;
}

static void open_display(void)
{
	static const EGLint config_attributes[] = {
		EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
		EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_NONE
	};
	static const EGLint context_attributes[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
	EGLint count;

	if (display == EGL_NO_DISPLAY)
	{
		display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
		eglInitialize(display, NULL, NULL);
		eglChooseConfig(display, config_attributes, &config, 1, &count);
	}
	surface = eglCreateWindowSurface(display, config, app->window, NULL);
	if (context == EGL_NO_CONTEXT)
		context = eglCreateContext(display, config, EGL_NO_CONTEXT, context_attributes);
	if (surface == EGL_NO_SURFACE || context == EGL_NO_CONTEXT || !eglMakeCurrent(display, surface, surface, context))
	{
		LOG("The display could not be opened (EGL %x)", eglGetError());
		return;
	}
	eglQuerySurface(display, surface, EGL_WIDTH, &surface_width);
	eglQuerySurface(display, surface, EGL_HEIGHT, &surface_height);
	eglSwapInterval(display, 1);
	if (!program)
	{
		program = glCreateProgram();
		glAttachShader(program, compile(GL_VERTEX_SHADER, vertex_shader));
		glAttachShader(program, compile(GL_FRAGMENT_SHADER, fragment_shader));
		glBindAttribLocation(program, 0, "place");
		glBindAttribLocation(program, 1, "source");
		glLinkProgram(program);
		size_uniform = glGetUniformLocation(program, "size");
		prescale_uniform = glGetUniformLocation(program, "prescale");
		glGenTextures(1, &texture);
		glBindTexture(GL_TEXTURE_2D, texture);
		glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 2 * S32_VIDEO_MAX_WIDTH, S32_VIDEO_HEIGHT, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter == FILTER_NEAREST ? GL_NEAREST : GL_LINEAR);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter == FILTER_NEAREST ? GL_NEAREST : GL_LINEAR);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	}
	LOG("Display %dx%d", surface_width, surface_height);
}

static void close_display(void)
{
	if (display == EGL_NO_DISPLAY)
		return;
	eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
	if (surface != EGL_NO_SURFACE)
		eglDestroySurface(display, surface);
	surface = EGL_NO_SURFACE;
}

/* The frames go to a thread of their own, which owns the display: the game's thread hands it each frame (three
   buffers: the one it shows, the newest, and one to write) and goes on, while it uploads, draws and swaps */
typedef struct shown_frame
{
	uint32_t pixels[S32_VIDEO_HEIGHT * 2 * S32_VIDEO_MAX_WIDTH];    /* 'width' pixels a row, no gaps */
	int width;
} shown_frame;

static shown_frame shown_frames[3];
static int frame_newest = -1, frame_showing = -1;
static enum { WINDOW_NOTHING, WINDOW_OPEN, WINDOW_CLOSE } window_command;
static bool window_open;               /* the game's thread's view: a window to show frames in */
static pthread_mutex_t render_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t render_wake = PTHREAD_COND_INITIALIZER;
static uint64_t frames_presented;

static void present(const shown_frame *frame)
{
	const int width = frame->width;

	glBindTexture(GL_TEXTURE_2D, texture);
	glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
	glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, S32_VIDEO_HEIGHT, GL_RGBA, GL_UNSIGNED_BYTE, frame->pixels);
	{
		/* one screen fills the 4:3 panel, as on the arcade's monitor; two side by side keep the aspect of each */
		const float aspect = (float)surface_width / (float)surface_height;
		const float wanted = (width > S32_VIDEO_MAX_WIDTH ? 2.0f : 1.0f) * 4.0f / 3.0f;
		const float x = aspect > wanted ? wanted / aspect : 1.0f;
		const float y = aspect > wanted ? 1.0f : aspect / wanted;
		const float right = (float)width, bottom = (float)S32_VIDEO_HEIGHT;
		const GLfloat places[] = { -x, y, x, y, -x, -y, x, -y };
		const GLfloat sources[] = { 0, 0, right, 0, 0, bottom, right, bottom };
		float prescale_x = (float)(int)((float)surface_width * x / (float)width);
		float prescale_y = (float)(int)((float)surface_height * y / (float)S32_VIDEO_HEIGHT);

		if (filter != FILTER_SHARP || prescale_x < 1)
			prescale_x = 1;
		if (filter != FILTER_SHARP || prescale_y < 1)
			prescale_y = 1;
		glViewport(0, 0, surface_width, surface_height);
		glClearColor(0, 0, 0, 1);
		glClear(GL_COLOR_BUFFER_BIT);
		glUseProgram(program);
		glUniform2f(size_uniform, 2 * S32_VIDEO_MAX_WIDTH, S32_VIDEO_HEIGHT);
		glUniform2f(prescale_uniform, prescale_x, prescale_y);
		glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, places);
		glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 0, sources);
		glEnableVertexAttribArray(0);
		glEnableVertexAttribArray(1);
		glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
	}
	eglSwapBuffers(display, surface);
}

static void *render_thread(void *unused)
{
	(void)unused;
	pthread_mutex_lock(&render_lock);
	for (;;)
	{
		if (window_command == WINDOW_OPEN)
		{
			open_display();
			if (surface != EGL_NO_SURFACE)
			{
				glClearColor(0, 0, 0, 1);
				glClear(GL_COLOR_BUFFER_BIT);
				eglSwapBuffers(display, surface);
			}
			window_command = WINDOW_NOTHING;
			pthread_cond_broadcast(&render_wake);
		}
		else if (window_command == WINDOW_CLOSE)
		{
			close_display();
			window_command = WINDOW_NOTHING;
			pthread_cond_broadcast(&render_wake);
		}
		else if (frame_newest >= 0 && surface != EGL_NO_SURFACE)
		{
			frame_showing = frame_newest;
			frame_newest = -1;
			pthread_mutex_unlock(&render_lock);
			present(&shown_frames[frame_showing]);
			pthread_mutex_lock(&render_lock);
			frame_showing = -1;
			frames_presented++;
		}
		else
			pthread_cond_wait(&render_wake, &render_lock);
	}
	return NULL;
}

/* the game's thread: a window opened or closed, done when the render thread has done it (the glue wants a
   closed window let go of before its command returns) */
static void command_window(int command)
{
	pthread_mutex_lock(&render_lock);
	window_command = command;
	pthread_cond_broadcast(&render_wake);
	while (window_command != WINDOW_NOTHING)
		pthread_cond_wait(&render_wake, &render_lock);
	pthread_mutex_unlock(&render_lock);
	window_open = command == WINDOW_OPEN;
}

static void start_render_thread(void)
{
	pthread_t thread;

	pthread_create(&thread, NULL, render_thread, NULL);
}

static double video_seconds, present_seconds;
static double shown_this_frame;        /* on_frame_shown's time in the frame now running */

static void on_frame_shown(void)
{
	const double start = now_seconds();
	shown_frame *frame;
	int slot = 0;

	s32_video_draw_frame();
	video_seconds += now_seconds() - start;
	if (window_open)
	{
		/* a buffer neither shown nor the newest */
		pthread_mutex_lock(&render_lock);
		while (slot == frame_newest || slot == frame_showing)
			slot++;
		pthread_mutex_unlock(&render_lock);
		frame = &shown_frames[slot];
		frame->width = 0;
		{
			int widths[2] = { 0, 0 };
			int at = 0;

			for (int screen = 0; screen < 2; screen++)
				if ((shown_screens >> screen) & 1)
				{
					(void)s32_video_frame(screen, &widths[screen]);
					frame->width += widths[screen];
				}
			for (int screen = 0; screen < 2; screen++)
				if ((shown_screens >> screen) & 1)
				{
					const uint32_t *pixels = s32_video_frame(screen, NULL);

					for (int y = 0; y < S32_VIDEO_HEIGHT; y++)
						memcpy(&frame->pixels[y * frame->width + at], &pixels[y * S32_VIDEO_MAX_WIDTH],
							(size_t)widths[screen] * sizeof(uint32_t));
					at += widths[screen];
				}
		}
		pthread_mutex_lock(&render_lock);
		frame_newest = slot;
		pthread_cond_broadcast(&render_wake);
		pthread_mutex_unlock(&render_lock);
	}
	present_seconds += now_seconds() - start;
	shown_this_frame += now_seconds() - start;
}

/* ---- the sound: the sampler's rate taken to the card's, a ring the card's callback empties ---- */

static int16_t ring[RING_FRAMES * 2];
static atomic_uint ring_written, ring_read;    /* stereo frames, counted on and on */
static int16_t output_buffers[OUTPUT_BUFFERS][OUTPUT_PERIOD * 2];
static int output_next;
static atomic_uint underruns;
static SLObjectItf engine_object, mixer_object, player_object;
static SLPlayItf player_play;
static SLAndroidSimpleBufferQueueItf player_queue;
static bool sound_on;
static double resample_at;             /* where the next output sample is, in the mix's samples */
static int16_t resample_history[4][2]; /* the mix's last four samples, for the cubic */
static bool paused;

static void on_buffer_played(SLAndroidSimpleBufferQueueItf queue, void *context_unused)
{
	int16_t *buffer = output_buffers[output_next];
	const unsigned read = atomic_load_explicit(&ring_read, memory_order_relaxed);
	const unsigned queued = atomic_load_explicit(&ring_written, memory_order_acquire) - read;
	unsigned count = queued < OUTPUT_PERIOD ? queued : OUTPUT_PERIOD;

	(void)context_unused;
	if (paused)
		count = 0;
	for (unsigned frame = 0; frame < count; frame++)
	{
		const unsigned at = (read + frame) % RING_FRAMES;

		buffer[frame * 2] = ring[at * 2];
		buffer[frame * 2 + 1] = ring[at * 2 + 1];
	}
	if (count < OUTPUT_PERIOD)
	{
		memset(&buffer[count * 2], 0, (OUTPUT_PERIOD - count) * 2 * sizeof(int16_t));
		if (!paused && read + count != 0)    /* (not before the game's first sound) */
			atomic_fetch_add(&underruns, 1);
	}
	atomic_store_explicit(&ring_read, read + count, memory_order_release);
	(*queue)->Enqueue(queue, buffer, OUTPUT_PERIOD * 2 * sizeof(int16_t));
	output_next = (output_next + 1) % OUTPUT_BUFFERS;
}

static void open_sound(void)
{
	SLEngineItf engine;
	SLDataLocator_AndroidSimpleBufferQueue queue_locator = { SL_DATALOCATOR_ANDROIDSIMPLEBUFFERQUEUE, OUTPUT_BUFFERS };
	SLDataFormat_PCM format = { SL_DATAFORMAT_PCM, 2, SL_SAMPLINGRATE_48, SL_PCMSAMPLEFORMAT_FIXED_16,
		SL_PCMSAMPLEFORMAT_FIXED_16, SL_SPEAKER_FRONT_LEFT | SL_SPEAKER_FRONT_RIGHT, SL_BYTEORDER_LITTLEENDIAN };
	SLDataSource source = { &queue_locator, &format };
	SLDataLocator_OutputMix mix_locator = { SL_DATALOCATOR_OUTPUTMIX, NULL };
	SLDataSink sink = { &mix_locator, NULL };
	const SLInterfaceID interfaces[] = { SL_IID_ANDROIDSIMPLEBUFFERQUEUE };
	const SLboolean required[] = { SL_BOOLEAN_TRUE };

	if (slCreateEngine(&engine_object, 0, NULL, 0, NULL, NULL) != SL_RESULT_SUCCESS
		|| (*engine_object)->Realize(engine_object, SL_BOOLEAN_FALSE) != SL_RESULT_SUCCESS
		|| (*engine_object)->GetInterface(engine_object, SL_IID_ENGINE, &engine) != SL_RESULT_SUCCESS
		|| (*engine)->CreateOutputMix(engine, &mixer_object, 0, NULL, NULL) != SL_RESULT_SUCCESS
		|| (*mixer_object)->Realize(mixer_object, SL_BOOLEAN_FALSE) != SL_RESULT_SUCCESS)
	{
		LOG("No sound: OpenSL ES did not start");
		return;
	}
	mix_locator.outputMix = mixer_object;
	if ((*engine)->CreateAudioPlayer(engine, &player_object, &source, &sink, 1, interfaces, required) != SL_RESULT_SUCCESS
		|| (*player_object)->Realize(player_object, SL_BOOLEAN_FALSE) != SL_RESULT_SUCCESS
		|| (*player_object)->GetInterface(player_object, SL_IID_PLAY, &player_play) != SL_RESULT_SUCCESS
		|| (*player_object)->GetInterface(player_object, SL_IID_ANDROIDSIMPLEBUFFERQUEUE, &player_queue) != SL_RESULT_SUCCESS
		|| (*player_queue)->RegisterCallback(player_queue, on_buffer_played, NULL) != SL_RESULT_SUCCESS)
	{
		LOG("No sound: no player");
		return;
	}
	memset(output_buffers, 0, sizeof(output_buffers));
	for (int buffer = 0; buffer < OUTPUT_BUFFERS; buffer++)
		(*player_queue)->Enqueue(player_queue, output_buffers[buffer], OUTPUT_PERIOD * 2 * sizeof(int16_t));
	(*player_play)->SetPlayState(player_play, SL_PLAYSTATE_PLAYING);
	sound_on = true;
}

static void close_sound(void)
{
	if (player_object)
		(*player_object)->Destroy(player_object);
	if (mixer_object)
		(*mixer_object)->Destroy(mixer_object);
	if (engine_object)
		(*engine_object)->Destroy(engine_object);
	player_object = mixer_object = engine_object = NULL;
	sound_on = false;
}

/* a frame's mix, at the sampler's rate, into the ring at the card's: a cubic (Catmull-Rom) through the mix's
   samples. What does not fit (the card stopped) is dropped */
static void queue_sound(const int16_t *mix, size_t count)
{
	const double step = (double)sound_mix_rate() / OUTPUT_RATE;
	unsigned written = atomic_load_explicit(&ring_written, memory_order_relaxed);
	const unsigned read = atomic_load_explicit(&ring_read, memory_order_acquire);

	for (size_t sample = 0; sample < count; sample++)
	{
		memmove(resample_history[0], resample_history[1], 3 * sizeof(resample_history[0]));
		resample_history[3][0] = mix[sample * 2];
		resample_history[3][1] = mix[sample * 2 + 1];
		/* the output samples between the history's second and third samples (resample_at in [0, 1)) */
		while (resample_at < 1.0)
		{
			const float t = (float)resample_at;

			if (written - read < RING_FRAMES)
			{
				for (int channel = 0; channel < 2; channel++)
				{
					const float p0 = resample_history[0][channel], p1 = resample_history[1][channel];
					const float p2 = resample_history[2][channel], p3 = resample_history[3][channel];
					const float value = p1 + 0.5f * t * (p2 - p0 + t * (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3
						+ t * (3.0f * (p1 - p2) + p3 - p0)));

					ring[(written % RING_FRAMES) * 2 + channel] = (int16_t)clamp((int)value, -32768, 32767);
				}
				written++;
			}
			resample_at += step;
		}
		resample_at -= 1.0;
	}
	atomic_store_explicit(&ring_written, written, memory_order_release);
}

/* ---- the controls ---- */

static atomic_int raw_wheel = 128, raw_gas = PEDAL_REST, raw_brake = PEDAL_REST, raw_buttons;
static int gas_floor = PEDAL_FLOOR_FIRST, brake_floor = PEDAL_FLOOR_FIRST;
static bool floors_changed;
static char floors_path[600];

static void *cabinet_reader(void *parameter)
{
	int analog = open("/dev/umidokey3", O_RDONLY);
	int buttons = open("/dev/umidokey", O_RDONLY);

	(void)parameter;
	for (;;)
	{
		uint8_t bytes[8];

		if (read(analog, bytes, sizeof(bytes)) >= 3)
		{
			atomic_store(&raw_brake, bytes[0]);
			atomic_store(&raw_gas, bytes[1]);
			atomic_store(&raw_wheel, bytes[2]);
		}
		if (read(buttons, bytes, sizeof(bytes)) >= 2)
			atomic_store(&raw_buttons, bytes[0] | bytes[1] << 8);
		usleep(4000);
	}
	return NULL;
}

static void load_floors(void)
{
	FILE *input = fopen(floors_path, "r");

	if (!input)
		return;
	if (fscanf(input, "%d %d", &gas_floor, &brake_floor) != 2)
		gas_floor = brake_floor = PEDAL_FLOOR_FIRST;
	gas_floor = clamp(gas_floor, 0, PEDAL_REST - 32);
	brake_floor = clamp(brake_floor, 0, PEDAL_REST - 32);
	fclose(input);
}

static void save_floors(void)
{
	FILE *output;

	if (!floors_changed || !(output = fopen(floors_path, "w")))
		return;
	fprintf(output, "%d %d\n", gas_floor, brake_floor);
	fclose(output);
	floors_changed = false;
}

static void start_cabinet(void)
{
	pthread_t reader;
	uint8_t bytes[8];
	int probe = open("/dev/umidokey3", O_RDONLY);

	if (probe < 0)
		return;
	cabinet = read(probe, bytes, sizeof(bytes)) >= 3;
	close(probe);
	if (!cabinet)
		return;
	load_floors();
	pthread_create(&reader, NULL, cabinet_reader, NULL);
	LOG("Reading the cabinet's wheel, pedals and buttons");
}

/* a pedal's travel (255 at rest, the floor fully pressed) as the game's 0-255; the floor learns the lowest seen */
static int pedal(int raw, int *floor)
{
	if (raw < *floor)
	{
		*floor = raw;
		floors_changed = true;
	}
	if (raw >= PEDAL_REST - PEDAL_DEAD)
		return 0;
	return clamp((PEDAL_REST - PEDAL_DEAD - raw) * 255 / (PEDAL_REST - PEDAL_DEAD - *floor), 0, 255);
}

/* The keyboard and game controllers, as their events leave them */
static bool keys[AKEYCODE_PROFILE_SWITCH + 1];
static float stick_x, trigger_gas, trigger_brake;

/* The cabinet's umidokey2 is an input device that repeats the wheel, the gas and the brake as key presses (left,
   right, A, B), which the game reads whole from /dev/umidokey3: nothing it sends is the game's. A device is known by
   its name (OutRunnersActivity.deviceName), asked once: Android gives a device connected again a new number */
#define IGNORED_DEVICE      "umidokey2"
#define KNOWN_DEVICES       16

typedef struct device_question
{
	int32_t device;
	bool ignored;
} device_question;

static void *ask_device(void *parameter)
{
	device_question *question = (device_question *)parameter;
	JavaVM *vm = app->activity->vm;
	JNIEnv *env;

	if ((*vm)->AttachCurrentThread(vm, &env, NULL) != JNI_OK)
		return NULL;
	{
		jobject activity = app->activity->clazz;
		jclass type = (*env)->GetObjectClass(env, activity);
		jmethodID method = (*env)->GetMethodID(env, type, "deviceName", "(I)Ljava/lang/String;");
		jstring name = method ? (jstring)(*env)->CallObjectMethod(env, activity, method, (jint)question->device) : NULL;

		if ((*env)->ExceptionCheck(env))
			(*env)->ExceptionClear(env);
		else if (name)
		{
			const char *chars = (*env)->GetStringUTFChars(env, name, NULL);

			question->ignored = strcmp(chars, IGNORED_DEVICE) == 0;
			LOG("Input device %d, %s%s", (int)question->device, chars, question->ignored ? ": ignored" : "");
			(*env)->ReleaseStringUTFChars(env, name, chars);
		}
	}
	(*vm)->DetachCurrentThread(vm);
	return NULL;
}

/* (asked on a thread of its own: the events are read on the stack of one of the game's tasks (runtime/src/tasks.c),
   where Java cannot be called: it takes a stack that is not its thread's for one that has overflowed, and hangs) */
static bool device_ignored(int32_t device)
{
	static device_question known[KNOWN_DEVICES];
	static unsigned known_count;
	device_question *question;
	pthread_t thread;

	for (unsigned index = 0; index < known_count && index < KNOWN_DEVICES; index++)
		if (known[index].device == device)
			return known[index].ignored;
	question = &known[known_count++ % KNOWN_DEVICES];
	question->device = device;
	question->ignored = false;
	if (pthread_create(&thread, NULL, ask_device, question) == 0)
		pthread_join(thread, NULL);
	return question->ignored;
}

static int32_t on_input(struct android_app *unused, AInputEvent *event)
{
	(void)unused;
	if (device_ignored(AInputEvent_getDeviceId(event)))
		return 1;    /* (taken: Android makes a Back of a B nobody takes, which would quit) */
	if (AInputEvent_getType(event) == AINPUT_EVENT_TYPE_KEY)
	{
		const int32_t code = AKeyEvent_getKeyCode(event);
		const bool down = AKeyEvent_getAction(event) == AKEY_EVENT_ACTION_DOWN;

		if (code == AKEYCODE_VOLUME_UP || code == AKEYCODE_VOLUME_DOWN || code == AKEYCODE_VOLUME_MUTE)
			return 0;    /* (the system's) */
		if (code == AKEYCODE_BACK && !down)
			quitting = true;
		if (code >= 0 && code < (int32_t)(sizeof(keys) / sizeof(keys[0])))
			keys[code] = down;
		return 1;
	}
	if (AInputEvent_getType(event) == AINPUT_EVENT_TYPE_MOTION
		&& (AInputEvent_getSource(event) & AINPUT_SOURCE_JOYSTICK) == AINPUT_SOURCE_JOYSTICK)
	{
		stick_x = AMotionEvent_getAxisValue(event, AMOTION_EVENT_AXIS_X, 0);
		trigger_gas = AMotionEvent_getAxisValue(event, AMOTION_EVENT_AXIS_RTRIGGER, 0);
		if (trigger_gas == 0)
			trigger_gas = AMotionEvent_getAxisValue(event, AMOTION_EVENT_AXIS_GAS, 0);
		trigger_brake = AMotionEvent_getAxisValue(event, AMOTION_EVENT_AXIS_LTRIGGER, 0);
		if (trigger_brake == 0)
			trigger_brake = AMotionEvent_getAxisValue(event, AMOTION_EVENT_AXIS_BRAKE, 0);
		return 1;
	}
	return 0;
}

static void on_command(struct android_app *unused, int32_t command)
{
	(void)unused;
	switch (command)
	{
		case APP_CMD_INIT_WINDOW:
			if (app->window)
				command_window(WINDOW_OPEN);
			break;
		case APP_CMD_TERM_WINDOW:
			command_window(WINDOW_CLOSE);
			break;
		case APP_CMD_PAUSE:
			paused = true;
			break;
		case APP_CMD_RESUME:
			paused = false;
			break;
		case APP_CMD_STOP:
		case APP_CMD_SAVE_STATE:
			if (script)
				break;    /* (a script's run keeps nothing) */
			save_eeprom();
			save_backup_ram();
			save_floors();
			break;
		case APP_CMD_DESTROY:
			quitting = true;
			break;
		default:
			break;
	}
}

/* the system's events; while the game is not in front, until it is again or ends */
static void read_events(void)
{
	for (;;)
	{
		int events;
		struct android_poll_source *source;
		const bool waiting = (paused || !window_open) && !quitting && !app->destroyRequested;

		while (ALooper_pollOnce(waiting ? 100 : 0, NULL, &events, (void **)&source) >= 0)
		{
			if (source)
				source->process(app, source);
			if (!waiting)
				continue;
			break;
		}
		if (!((paused || !window_open) && !quitting && !app->destroyRequested))
			return;
	}
}

static int wheel[PLAYERS] = { WHEEL_CENTRE, WHEEL_CENTRE };
static int gas[PLAYERS], brake[PLAYERS];
static int quit_held, test_held;

static int steer(int position, bool left, bool right)
{
	if (left != right)
		return clamp(position + (right ? WHEEL_TURN : -WHEEL_TURN), WHEEL_LEFT, WHEEL_RIGHT);
	if (position < WHEEL_CENTRE)
		return position + WHEEL_RETURN > WHEEL_CENTRE ? WHEEL_CENTRE : position + WHEEL_RETURN;
	return position - WHEEL_RETURN < WHEEL_CENTRE ? WHEEL_CENTRE : position - WHEEL_RETURN;
}

static int press(int position, bool held)
{
	return clamp(position + (held ? PEDAL_PRESS : -PEDAL_LIFT), 0, 0xff);
}

static double paused_seconds;          /* time not in front, which the pace does not count */

static void on_controls_update(void)
{
	s32_inputs *input = &s32_board.input;
	bool shift_up = false, shift_down = false, music = false, previous = false, next = false;
	bool coin = false, start = false, test = false, service = false;

	{
		const bool was_paused = paused || !window_open;
		const double before = now_seconds();

		read_events();
		if (was_paused)
			paused_seconds += now_seconds() - before;
	}
	if (quitting || app->destroyRequested)
	{
		program_stop();
		return;
	}
	if (script)
	{
		s32_script_apply(script, s32_board.frame);
		return;
	}

	if (cabinet)
	{
		const int buttons = atomic_load(&raw_buttons);
		const int raw = atomic_load(&raw_wheel);

		/* 0-255 onto the game's travel, 128 at the centre */
		wheel[0] = clamp(WHEEL_CENTRE + (raw - 128) * (WHEEL_RIGHT - WHEEL_CENTRE) / 127, WHEEL_LEFT, WHEEL_RIGHT);
		gas[0] = pedal(atomic_load(&raw_gas), &gas_floor);
		brake[0] = pedal(atomic_load(&raw_brake), &brake_floor);
		start = (buttons & RAW_START) != 0;
		coin = (buttons & RAW_LIVE) != 0;
		music = (buttons & RAW_VIEW) != 0;
		shift_up = (buttons & RAW_SHIFT_UP) != 0;
		shift_down = (buttons & RAW_SHIFT_DOWN) != 0;
		quit_held = (start && coin) ? quit_held + 1 : 0;
		test_held = (coin && music) ? test_held + 1 : 0;
		if (quit_held == QUIT_FRAMES)
			ANativeActivity_finish(app->activity);
		test = test_held >= TEST_FRAMES;
		if (test)
			coin = music = false;
	}
	else
	{
		/* a keyboard and a game controller, as ports/sdl2 has them */
		const bool left = keys[AKEYCODE_DPAD_LEFT], right = keys[AKEYCODE_DPAD_RIGHT];

		wheel[0] = steer(wheel[0], left, right);
		gas[0] = press(gas[0], keys[AKEYCODE_DPAD_UP] || keys[AKEYCODE_BUTTON_A]);
		brake[0] = press(brake[0], keys[AKEYCODE_DPAD_DOWN] || keys[AKEYCODE_BUTTON_B]);
		if (stick_x > STICK_DEAD_ZONE || stick_x < -STICK_DEAD_ZONE)
			wheel[0] = clamp(WHEEL_CENTRE + (int)(stick_x * (WHEEL_RIGHT - WHEEL_CENTRE)), WHEEL_LEFT, WHEEL_RIGHT);
		if ((int)(trigger_gas * 255) > gas[0])
			gas[0] = (int)(trigger_gas * 255);
		if ((int)(trigger_brake * 255) > brake[0])
			brake[0] = (int)(trigger_brake * 255);
		shift_up = keys[AKEYCODE_Q] || keys[AKEYCODE_BUTTON_R1];
		shift_down = keys[AKEYCODE_A] || keys[AKEYCODE_BUTTON_L1];
		music = keys[AKEYCODE_SPACE] || keys[AKEYCODE_BUTTON_Y];
		previous = keys[AKEYCODE_LEFT_BRACKET];
		next = keys[AKEYCODE_RIGHT_BRACKET];
		coin = keys[AKEYCODE_5] || keys[AKEYCODE_BUTTON_SELECT];
		start = keys[AKEYCODE_1] || keys[AKEYCODE_ENTER] || keys[AKEYCODE_BUTTON_START];
		test = keys[AKEYCODE_F2];
		service = keys[AKEYCODE_9];
	}

	/* player 1's 315-5296; its ports are active low. Player 2 stays idle */
	input->port_a[0] = (uint8_t)(0xff & ~(shift_up ? 0x01 : 0) & ~(shift_down ? 0x02 : 0));
	input->port_b[0] = (uint8_t)(0xff & ~(music ? 0x01 : 0) & ~(previous ? 0x02 : 0) & ~(next ? 0x04 : 0));
	input->port_e[0] = (uint8_t)(0xff & ~(coin ? 0x04 : 0) & ~(start ? 0x10 : 0) & ~(service ? 0x01 : 0)
		& ~(test ? 0x02 : 0));
	input->port_a[1] = input->port_b[1] = input->port_e[1] = 0xff;
	input->analog[0] = (uint8_t)wheel[0];
	input->analog[1] = (uint8_t)gas[0];
	input->analog[2] = (uint8_t)brake[0];
	input->analog[3] = (uint8_t)wheel[1];
	input->analog[6] = (uint8_t)gas[1];
	input->analog[7] = (uint8_t)brake[1];
}

/* ---- the frame ---- */

static double next_frame;
static double frame_started, game_seconds, sound_seconds, wait_seconds, stats_since;
static uint64_t stats_frames, presented_before;

static void report_stats(void)
{
	const double now = now_seconds();

	if (!stats || now - stats_since < 5.0)
		return;
	if (stats_frames)
		LOG("%.2f fps (%.2f shown) | a frame: game %.2f ms, video %.2f ms, handed over %.2f ms, sound %.2f ms, waiting %.2f ms"
			" | sound underruns %u",
			(double)stats_frames / (now - stats_since), (double)(frames_presented - presented_before) / (now - stats_since),
			1000 * game_seconds / (double)stats_frames,
			1000 * video_seconds / (double)stats_frames, 1000 * (present_seconds - video_seconds) / (double)stats_frames,
			1000 * sound_seconds / (double)stats_frames, 1000 * wait_seconds / (double)stats_frames,
			atomic_exchange(&underruns, 0));
	stats_since = now;
	presented_before = frames_presented;
	stats_frames = 0;
	game_seconds = video_seconds = present_seconds = sound_seconds = wait_seconds = 0;
}

/* the game waits until the card has all but RING_TARGET of the sound queued; without sound, for the frame's time */
static void wait_for_frame(void)
{
	const double start = now_seconds();

	if (sound_on && !paused)
	{
		while (atomic_load(&ring_written) - atomic_load(&ring_read) > RING_TARGET)
		{
			usleep(1000);
			if (now_seconds() - start > 0.25)
				break;    /* (the card stopped) */
		}
	}
	else
	{
		double now;

		next_frame += 1.0 / S32_FRAME_RATE + paused_seconds;
		if (start > next_frame + 0.25)
			next_frame = start;
		while ((now = now_seconds()) < next_frame)
		{
			const double left = next_frame - now;
			if (left > 0.002)
				usleep((useconds_t)((left - 0.001) * 1e6));
		}
	}
	paused_seconds = 0;
	wait_seconds += now_seconds() - start;
}

static void on_frame_done(void)
{
	double start = now_seconds();
	size_t count;
	const int16_t *mix;

	/* the frame's time less what the video and the showing took, counted apart, and time not in front */
	game_seconds += start - frame_started - shown_this_frame - paused_seconds;
	shown_this_frame = 0;
	if (s32_board.time_passes)
		s32_board.time_passes(s32_board.cycles);
	sound_end_frame(s32_board.cycles);
	if (video_hashes)
		fprintf(video_hashes, "%llu %016llx\n", (unsigned long long)(program_frames() - 1),
			(unsigned long long)s32_video_frame_hash());
	if (script && s32_script_frames(script) && program_frames() >= s32_script_frames(script))
	{
		LOG("The script came to its end");
		quitting = true;
		ANativeActivity_finish(app->activity);
	}
	mix = sound_frame_mix(&count);
	if (sound_on)
		queue_sound(mix, count);
	sound_seconds += now_seconds() - start;

	if (program_frames() == 1 && settings_after_boot && settings_apply(&wanted_settings))
	{
		LOG("Settings written to the EEPROM after the game's first frame: %s", settings_changes());
		save_eeprom();
	}
	if (program_frames() % 600 == 0 && !script)
	{
		save_eeprom();
		save_backup_ram();
		save_floors();
	}
	wait_for_frame();
	stats_frames++;
	report_stats();
	frame_started = now_seconds();
}

static void on_irq_changed(bool asserted)
{
	program_irq_line(asserted);
}

static void on_log(const char *message)
{
	(void)message;
}

void android_main(struct android_app *state)
{
	char assets_folder[600];
	const char *problem;
	char *option;

	app = state;
	app->onAppCmd = on_command;
	app->onInputEvent = on_input;
	pin_to_core(0);

	snprintf(saves, sizeof(saves), "%s", app->activity->internalDataPath);
	mkdir(saves, 0700);
	if ((option = intent_option("region")) != NULL)
	{
		if (game_region_named(option) >= 0)
			game_region = (game_region_id)game_region_named(option);
		else
			LOG("Unknown region %s: the World's", option);
		free(option);
	}
	{
		/* (each region's own: a region's program puts its defaults back in another's settings) */
		const char *suffix = game_region == REGION_WORLD ? "" : game_region == REGION_USA ? "_usa" : "_japan";

		snprintf(eeprom_path, sizeof(eeprom_path), "%s/orunners%s.eeprom", saves, suffix);
		snprintf(backup_ram_path, sizeof(backup_ram_path), "%s/orunners%s.bookkeeping", saves, suffix);
	}
	snprintf(floors_path, sizeof(floors_path), "%s/pedals.txt", saves);
	snprintf(assets_folder, sizeof(assets_folder), "%s/assets", saves);

	if ((option = intent_option("screen")) != NULL)
	{
		shown_screens = strcmp(option, "right") == 0 ? 2 : (strcmp(option, "both") == 0 ? 3 : 1);
		free(option);
	}
	if ((option = intent_option("filter")) != NULL)
	{
		filter = strcmp(option, "smooth") == 0 ? FILTER_SMOOTH : (strcmp(option, "nearest") == 0 ? FILTER_NEAREST : FILTER_SHARP);
		free(option);
	}
	if ((option = intent_option("script")) != NULL)
	{
		char error[256];

		if (!(script = s32_script_load(option, error, sizeof(error))))
			LOG("The control script cannot be read: %s", error);
		free(option);
	}
	if ((option = intent_option("video_hashes")) != NULL)
	{
		video_hashes = fopen(option, "w");
		free(option);
	}
	{
		static const char *const names[] = { "difficulty", "time", "free_play", "attract_sound" };
		int *const values[] = { &wanted_settings.difficulty, &wanted_settings.time, &wanted_settings.free_play,
			&wanted_settings.attract_sound };

		for (int index = 0; index < 4; index++)
			if ((option = intent_option(names[index])) != NULL
				|| (index == 2 && (option = intent_option("freeplay")) != NULL))
			{
				*values[index] = strcmp(option, "true") == 0 || strcmp(option, "on") == 0 ? 1
					: (strcmp(option, "false") == 0 || strcmp(option, "off") == 0 ? 0 : atoi(option));
				free(option);
			}
	}
	if ((option = intent_option("stats")) != NULL)
	{
		stats = strcmp(option, "1") == 0 || strcmp(option, "true") == 0;
		free(option);
	}

	/* the window first, so the screen is black while the assets load */
	start_render_thread();
	while (!app->window && !app->destroyRequested)
	{
		int events;
		struct android_poll_source *source;

		if (ALooper_pollOnce(100, NULL, &events, (void **)&source) >= 0 && source)
			source->process(app, source);
	}
	if (app->destroyRequested)
		exit(0);

	{
		const double start = now_seconds();

		char data_folder[700];

		snprintf(data_folder, sizeof(data_folder), "%s/regions/%s", assets_folder, game_region_name(game_region));
		if ((problem = copy_assets(assets_folder)) != NULL
			|| (problem = assets_load_region(assets_folder, game_region == REGION_WORLD ? NULL : data_folder)) != NULL)
		{
			LOG("The game cannot start: %s", problem);
			ANativeActivity_finish(app->activity);
			while (!app->destroyRequested)
			{
				int events;
				struct android_poll_source *source;

				if (ALooper_pollOnce(100, NULL, &events, (void **)&source) >= 0 && source)
					source->process(app, source);
			}
			exit(1);
		}
		LOG("Assets ready in %.1f s", now_seconds() - start);
	}

	start_cabinet();
	s32_video_screens = shown_screens;
	start_video_workers();
	open_sound();

	s32_board.irq_changed = on_irq_changed;
	s32_board.controls_update = on_controls_update;
	s32_board.log = on_log;
	s32_board.frame_timing = true;
	s32_board.program_at = data_byte_at;
	s32_init(NULL);
	s32_video_init_graphics(assets_graphics());
	s32_board.frame_shown = on_frame_shown;
	game_sound_open();
	if (!script)
	{
		load_eeprom();
		load_backup_ram();
		switch (settings_apply_before_boot(&wanted_settings))
		{
			case 1:
				LOG("Settings written to the EEPROM: %s", settings_changes());
				save_eeprom();
				break;
			case -1:
				settings_after_boot = true;    /* (the game repairs its settings when it starts: after that) */
				break;
			default:
				break;
		}
	}
	program_reset();
	program_frame_done = on_frame_done;
	next_frame = now_seconds();
	frame_started = stats_since = next_frame;

	program_run();

	if (!script)
	{
		save_eeprom();
		save_backup_ram();
		save_floors();
	}
	if (video_hashes)
		fclose(video_hashes);
	close_sound();
	command_window(WINDOW_CLOSE);
	LOG("Stopped");
	/* the game's state is the process's: the next start is a fresh one (the board, the tasks' stacks) */
	exit(0);
}

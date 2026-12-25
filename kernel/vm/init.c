// SPDX-License-Identifier: GPL-2.0
/* The only program in the test virtual machine: loads both modules, checks every result, switches off. */
#include <errno.h>
#include <fcntl.h>
#include <linux/uinput.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define SHIFT "/sys/module/oled_shift/parameters/"
#define CALL "/sys/module/fake_amdgpu/parameters/call"

static int failures;

static void expect(const char *what, const char *got, const char *want)
{
	int ok = !strcmp(got, want);

	failures += !ok;
	printf("%s: %s: %s%s%s\n", ok ? "ok" : "FAIL", what, got, ok ? "" : ", wanted ", ok ? "" : want);
}

static int put(const char *path, const char *text)
{
	int fd = open(path, O_WRONLY), err = 0;

	if (fd < 0)
		return errno;
	if (write(fd, text, strlen(text)) < 0)
		err = errno;
	close(fd);
	return err;
}

static const char *get(const char *path)
{
	static char text[128];
	int fd = open(path, O_RDONLY);
	ssize_t n = fd < 0 ? -1 : read(fd, text, sizeof(text) - 1);

	if (fd >= 0)
		close(fd);
	text[n > 0 ? n - 1 : 0] = 0;	/* without the newline */
	return text;
}

static int load(const char *path, const char *params)
{
	int fd = open(path, O_RDONLY);
	int err = syscall(SYS_finit_module, fd, params, 0) ? errno : 0;

	close(fd);
	return err;
}

static int unload(void)
{
	return syscall(SYS_delete_module, "oled_shift", O_NONBLOCK) ? errno : 0;
}

static void expect_error(const char *what, int got, int want)
{
	expect(what, got ? strerror(got) : "no error", want ? strerror(want) : "no error");
}

static void call(const char *how, const char *want)
{
	expect_error(how, put(CALL, how), 0);
	expect(how, get(CALL), want);
}

static void emit(int fd, int type, int code, int value)
{
	struct input_event events[] = { { .type = type, .code = code, .value = value }, { .type = EV_SYN } };

	if (write(fd, events, sizeof(events)) != sizeof(events))
		expect_error("send input", errno, 0);
}

static int input_device(const char *name, int type, int request, const int *codes, int count)
{
	struct uinput_setup setup = { .id.bustype = BUS_VIRTUAL };
	int fd = open("/dev/uinput", O_WRONLY);

	strcpy(setup.name, name);
	ioctl(fd, UI_SET_EVBIT, type);
	for (int i = 0; i < count; i++)
		ioctl(fd, request, codes[i]);
	ioctl(fd, UI_DEV_SETUP, &setup);
	expect_error(name, ioctl(fd, UI_DEV_CREATE) ? errno : 0, 0);
	return fd;
}

/* Milliseconds until the offset changes, and check that it moved by one pixel. */
static int until_step(int limit)
{
	int x, y, new_x, new_y, waited = 0;

	sscanf(get(SHIFT "offset"), "%d,%d", &x, &y);
	do {
		usleep(10000);
		waited += 10;
		sscanf(get(SHIFT "offset"), "%d,%d", &new_x, &new_y);
	} while (x == new_x && y == new_y && waited < limit);
	if (waited < limit && abs(x - new_x) + abs(y - new_y) != 1)
		expect("step size", get(SHIFT "offset"), "one pixel away");
	return waited;
}

static void expect_wait(const char *what, int got, int min, int max)
{
	int ok = got >= min && got <= max;

	failures += !ok;
	printf("%s: %s: %d ms (allowed %d to %d)\n", ok ? "ok" : "FAIL", what, got, min, max);
}

/* The service, with a step due every second and 4 seconds of patience, against a virtual mouse and touchpad. */
static void service(void)
{
	static const int wheel[] = { REL_X, REL_Y, REL_WHEEL };
	static const int fingers[] = { BTN_TOUCH, BTN_TOOL_FINGER, BTN_TOOL_DOUBLETAP, BTN_TOOL_TRIPLETAP };
	int mouse, pad;
	pid_t pid;

	mount("dev", "/dev", "devtmpfs", 0, NULL);
	expect_error("load uinput", load("/uinput.ko", ""), 0);
	mouse = input_device("mouse", EV_REL, UI_SET_RELBIT, wheel, 3);
	pad = input_device("touchpad", EV_KEY, UI_SET_KEYBIT, fingers, 4);
	pid = fork();
	if (!pid) {
		execl("/oled-shiftd", "oled-shiftd", "1", "4", NULL);
		_exit(1);
	}

	usleep(1300000);	/* a step is due by now, but nothing scrolls */
	for (int i = 0; i < 50; i++) {
		emit(mouse, EV_REL, REL_X, 1);
		usleep(5000);
	}
	expect_wait("moving the mouse is not enough", until_step(300), 300, 300);
	emit(mouse, EV_REL, REL_WHEEL, -1);
	expect_wait("wheel", until_step(1000), 0, 100);
	emit(mouse, EV_REL, REL_WHEEL, -1);
	expect_wait("not twice in a row", until_step(700), 700, 700);

	usleep(600000);
	emit(pad, EV_KEY, BTN_TOOL_FINGER, 1);
	emit(pad, EV_KEY, BTN_TOOL_FINGER, 0);
	emit(pad, EV_KEY, BTN_TOOL_DOUBLETAP, 1);
	usleep(60000);
	emit(pad, EV_KEY, BTN_TOOL_DOUBLETAP, 0);
	expect_wait("a tap is not enough", until_step(400), 400, 400);
	emit(pad, EV_KEY, BTN_TOOL_DOUBLETAP, 1);
	expect_wait("two fingers", until_step(1000), 150, 300);
	emit(pad, EV_KEY, BTN_TOOL_DOUBLETAP, 0);

	expect_wait("nothing at all", until_step(7000), 4700, 5300);
	usleep(1300000);
	ioctl(pad, UI_DEV_DESTROY);	/* unplugged while watched */
	usleep(100000);
	emit(mouse, EV_REL, REL_WHEEL, 1);
	expect_wait("wheel after unplugging the touchpad", until_step(1000), 0, 100);

	expect_error("service still runs", waitpid(pid, NULL, WNOHANG) ? ESRCH : 0, 0);
	kill(pid, SIGKILL);
	waitpid(pid, NULL, 0);
	put(SHIFT "offset", "0,0");
}

/* With checks running on other CPUs, a frame's offset must stay once it is shown. */
static void race(void)
{
	time_t end = time(NULL) + 8;
	int frames = 0, lost = 0;

	for (; time(NULL) < end; frames++) {
		const char *offset = frames % 2 ? "5,-5" : "-6,6";

		put(SHIFT "offset", offset);
		put(CALL, "show primary");
		lost += strcmp(get(SHIFT "shown"), offset) != 0;
	}
	printf("%s: %d of %d frames lost their offset to a check\n", lost ? "FAIL" : "ok", lost, frames);
	failures += lost || frames < 1000;
}

/* Draw frames from two processes while offsets change and the module comes and goes. */
static void stress(void)
{
	static const char *const calls[] = { "show primary", "check primary", "show overlay", "show cursor", "tear primary" };
	static const char *const offsets[] = { "1,1", "-8,8", "0,0", "8,-8\n", "99,99", "junk" };
	pid_t children[3];
	int loads = 0;
	time_t end;

	for (int c = 0; c < 3; c++) {
		children[c] = fork();
		for (unsigned int i = 0; !children[c]; i++) {
			if (c < 2)
				put(CALL, calls[i % 5]);
			else
				put(SHIFT "offset", offsets[i % 6]);
		}
	}
	for (end = time(NULL) + 5; time(NULL) < end; loads++) {
		int err = unload();

		while (err == EAGAIN || err == EBUSY)	/* a parameter file is open this moment */
			err = unload();
		if (err || (err = load("/oled_shift.ko", "offset=3,3"))) {
			expect_error("reload under load", err, 0);
			break;
		}
		usleep(2000);
	}
	for (int c = 0; c < 3; c++) {
		kill(children[c], SIGKILL);
		waitpid(children[c], NULL, 0);
	}
	printf("reloaded %d times while drawing\n", loads);
	failures += loads < 10;
}

int main(void)
{
	setvbuf(stdout, NULL, _IOLBF, 0);
	mount("proc", "/proc", "proc", 0, NULL);
	mount("sys", "/sys", "sysfs", 0, NULL);

	expect_error("load with a bad offset", load("/oled_shift.ko", "offset=99,0"), ERANGE);
	expect_error("load with junk", load("/oled_shift.ko", "offset=1;2"), EINVAL);
	expect_error("load without amdgpu", load("/oled_shift.ko", "offset=2,-1"), ENODEV);
	expect_error("load the fake amdgpu", load("/fake_amdgpu.ko", ""), 0);
	call("show primary", "0,0 clip 0,0");
	expect_error("load", load("/oled_shift.ko", "offset=2,-1"), 0);

	/* Nothing moves until a normal frame starts. */
	call("check primary", "0,0 clip 0,0");
	call("show overlay", "100,50 clip 100,50");
	call("show cursor", "0,50 hidden 3,0");
	call("tear primary", "0,0 clip 0,0");
	expect("shown", get(SHIFT "shown"), "0,0");

	/* Then everything on this screen moves together. */
	call("show primary", "2,-1 clip 2,-1 full");
	expect("shown", get(SHIFT "shown"), "2,-1");
	call("check primary", "2,-1 clip 2,-1");
	call("tear primary", "2,-1 clip 2,-1 full");
	call("show overlay", "102,49 clip 102,49 full");
	call("show cursor", "0,49 hidden 1,0");
	call("external primary", "0,0 clip 0,0");
	call("external cursor", "0,50 hidden 3,0");
	call("error primary", "0,0 clip 0,0");
	call("error cursor", "0,50 hidden 3,0");

	/* A new offset waits for the next frame, and bad ones change nothing. */
	expect_error("new offset", put(SHIFT "offset", "-8,8\n"), 0);
	expect_error("too far", put(SHIFT "offset", "9,0\n"), ERANGE);
	expect_error("junk", put(SHIFT "offset", "1,2,3\n"), EINVAL);
	expect("offset", get(SHIFT "offset"), "-8,8");
	call("show overlay", "102,49 clip 102,49 full");
	call("show primary", "-8,8 clip -8,8 full");
	call("show cursor", "0,58 hidden 11,0");
	expect("planes moved", get(SHIFT "planes_moved"), "6");

	expect_error("unload", unload(), 0);
	call("show primary", "0,0 clip 0,0");
	call("show cursor", "0,50 hidden 3,0");

	expect_error("load again", load("/oled_shift.ko", ""), 0);
	service();
	expect_error("start checks", put("/sys/module/fake_amdgpu/parameters/checkers", "1"), 0);
	race();
	stress();
	expect_error("last unload", unload(), 0);
	call("show primary", "0,0 clip 0,0");
	expect("kernel taint is only 'unsigned out-of-tree module'", get("/proc/sys/kernel/tainted"), "12288");

	printf("VM RESULT: %s\n", failures ? "FAIL" : "pass");
	sync();
	reboot(RB_POWER_OFF);
}

#ifndef LB_CONFIG_H
#define LB_CONFIG_H

#if !defined(LB_PROFILE_CORE) && !defined(LB_PROFILE_SHELL) && \
    !defined(LB_PROFILE_BASIC) && !defined(LB_PROFILE_FULL)
#define LB_PROFILE_FULL 1
#endif

#if defined(LB_PROFILE_CORE)
#ifndef LB_WITH_SHELL
#define LB_WITH_SHELL 0
#endif
#ifndef LB_APPLET_LEVEL
#define LB_APPLET_LEVEL 0
#endif
#elif defined(LB_PROFILE_SHELL)
#ifndef LB_WITH_SHELL
#define LB_WITH_SHELL 1
#endif
#ifndef LB_APPLET_LEVEL
#define LB_APPLET_LEVEL 0
#endif
#elif defined(LB_PROFILE_BASIC)
#ifndef LB_WITH_SHELL
#define LB_WITH_SHELL 1
#endif
#ifndef LB_APPLET_LEVEL
#define LB_APPLET_LEVEL 1
#endif
#else
#ifndef LB_WITH_SHELL
#define LB_WITH_SHELL 1
#endif
#ifndef LB_APPLET_LEVEL
#define LB_APPLET_LEVEL 2
#endif
#endif

#endif

#ifndef M3_QT_EXPORT_H
#define M3_QT_EXPORT_H
#include <QtGlobal>

#ifdef M3_QT_STATIC
#define M3_QT_API
#elif defined(M3_QT_BUILD_DLL)
#define M3_QT_API Q_DECL_EXPORT
#else
#define M3_QT_API Q_DECL_IMPORT
#endif

#endif

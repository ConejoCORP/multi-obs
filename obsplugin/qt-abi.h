/*
 * Le strict nécessaire de Qt 6 pour rec-guard.cpp, déclaré à la main : pas besoin des en-têtes de Qt
 * (plusieurs centaines de Mo) pour compiler le module.
 *
 * Qt garantit la compatibilité binaire de toute la série 6.x : l'ordre des méthodes virtuelles et les champs
 * ci-dessous (lus par des fonctions inline de Qt, donc figés) ne changent pas. Une autre version majeure
 * (Qt7Core.dll…) n'est pas chargée : le module se passe alors de cette partie (voir rec_guard_install).
 */
#pragma once

#define QT_DLL __declspec(dllimport)

class QEvent;
class QTimerEvent;
class QChildEvent;
class QMetaMethod;
class QObject;

struct QArrayData {
	volatile long ref; /* -1 : donnée statique, jamais libérée */
	QT_DLL static void deallocate(QArrayData *data, long long object_size, long long alignment) noexcept;
};

class QString {
public:
	QArrayData *d;
	const wchar_t *ptr;
	long long size;
	~QString()
	{
		if (d && d->ref != -1 && _InterlockedDecrement(&d->ref) == 0)
			QArrayData::deallocate(d, 2, 8);
	}
};

struct QMetaObject {
	enum Call { InvokeMetaMethod };
	class Connection {
		void *d_ptr;

	public:
		QT_DLL ~Connection();
	};
	QT_DLL int indexOfSignal(const char *signal) const;
	QT_DLL int indexOfSlot(const char *slot) const;
	QT_DLL int methodCount() const;
	QT_DLL static Connection connect(const QObject *sender, int signal, const QObject *receiver, int method,
					 int type, int *types);
};

struct QObjectData {
	void *vtable;
	QObject *q_ptr;
	QObject *parent;
	struct {
		void *d;
		QObject **ptr;
		long long size;
	} children;
};

class QObject {
public:
	QT_DLL virtual const QMetaObject *metaObject() const;
	QT_DLL virtual void *qt_metacast(const char *name);
	QT_DLL virtual int qt_metacall(QMetaObject::Call call, int id, void **args);
	QT_DLL explicit QObject(QObject *parent);
	QT_DLL virtual ~QObject();
	QT_DLL virtual bool event(QEvent *event);
	QT_DLL virtual bool eventFilter(QObject *watched, QEvent *event);
	QT_DLL QString objectName() const;
	QT_DLL static bool disconnect(const QObject *sender, const char *signal, const QObject *receiver,
				      const char *member);

protected:
	QT_DLL virtual void timerEvent(QTimerEvent *event);
	QT_DLL virtual void childEvent(QChildEvent *event);
	QT_DLL virtual void customEvent(QEvent *event);
	QT_DLL virtual void connectNotify(const QMetaMethod &signal);
	QT_DLL virtual void disconnectNotify(const QMetaMethod &signal);

public:
	QObjectData *d_ptr;
};

/* QAction (Qt6Gui.dll) : seul son texte est lu, l'objet n'est jamais créé ici. */
class QAction : public QObject {
public:
	QT_DLL QString text() const;
};

import os
import shutil

def misc_clean():
    for root, dirs, files in os.walk('.'):
        if root.endswith('keil'):
            for file in files:
                if os.path.splitext(file)[-1] != '.uvproj':
                    DeleteFile = os.path.join(root, file)
                    os.remove(DeleteFile)
            for dir in dirs:
                DeletePath = os.path.join(root, dir)
                shutil.rmtree(DeletePath)

        if root.endswith('proj'):
            for file in files:
                if os.path.splitext(file)[-1] != '.uvproj':
                    DeleteFile = os.path.join(root, file)
                    os.remove(DeleteFile)
            for dir in dirs:
                DeletePath = os.path.join(root, dir)
                shutil.rmtree(DeletePath)

        if root.endswith('gcc'):
            for file in files:
                if os.path.splitext(file)[0] != 'Makefile':
                    DeleteFile = os.path.join(root, file)
                    os.remove(DeleteFile)
            for dir in dirs:
                DeletePath = os.path.join(root, dir)
                shutil.rmtree(DeletePath)

misc_clean()
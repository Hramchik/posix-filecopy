#include <iostream>
#include <fcntl.h>
#include <unistd.h>

int main(int argc, char* argv[])
{
    if (argc != 3)
    {
        std::cerr << "Use only 2 arguments: a.txt b.txt\n";
        return 1;
    }

    ssize_t BytesRead = 0;
    const int BufferSize = 65536;
    char Buffer[BufferSize];

    int fd_copy = open(argv[1], O_RDONLY);
    int fd_copied = open(argv[2], O_WRONLY | O_CREAT, S_IRUSR | S_IWUSR);
    if (fd_copy == -1)
    {
        std::cerr << "Error opening file\n";
        return 2;
    }
    if (fd_copied == -1)
    {
        std::cerr << "Error opening file\n";
        return 2;
    }

    while (true)
    {
        BytesRead = read(fd_copy, Buffer, BufferSize);
        if (BytesRead < 0)
        {
            std::cerr << "Error reading file\n";
            return 3;
        }
        if (BytesRead == 0)
        {
            std::cout << "Copied complete!\n";
            break;
        }

        ssize_t writen = 0;
        ssize_t rewrite = writen;
        while (writen < BytesRead)
        {
            rewrite = write(fd_copied, Buffer + writen, BytesRead - writen);
            if (rewrite <= 0)
            {
                std::cerr << "Error writing to file\n";
                return 4;
            }
            writen += rewrite;
        }
        if (writen == -1)
        {
            std::cerr << "Error writing file\n";
            return 5;
        }
    }

    close(fd_copy);
    close(fd_copied);

    return 0;
}

#include <iostream>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <cerrno>
#include <cstdint>

enum class ErrorCode : int
{
    SUCCESS = 0,
    SUCCESS_ARGUMENT = 0,
    ARGUMENT_ERROR = 1,
    OPEN_ERROR = 2,
    READ_ERROR = 3,
    WRITE_ERROR = 4,

    // file exist
    FILE_EXISTS = 5,
    FILE_NOT_EXISTS = 6,
    FILE_NOT_ACCESS = 7,
    UNKNOWN_ERROR = 8,
    IS_SAME_FILE = 9,
};

ErrorCode ArgumentCount(int argc)
{
    if (argc != 3)
    {
        return ErrorCode::ARGUMENT_ERROR;
    }

    return ErrorCode::SUCCESS_ARGUMENT;
}

ErrorCode file_exists(const char* path)
{
    struct stat info{};
    int status = stat(path, &info);

    if (status == 0)
    {
        return ErrorCode::FILE_EXISTS;
    }
    if (status == -1)
    {
        switch (errno)
        {
        case ENOENT:
            return ErrorCode::FILE_NOT_EXISTS;
        case EACCES:
            return ErrorCode::FILE_NOT_ACCESS;
        default:
            return ErrorCode::UNKNOWN_ERROR;
        }
    }
    return ErrorCode::UNKNOWN_ERROR;
}

int main(int argc, char *argv[])
{
    ErrorCode status = ArgumentCount(argc);

    switch (status)
    {
    case ErrorCode::SUCCESS_ARGUMENT:
        {
            ErrorCode file_status = file_exists(argv[2]);

            int fd_copy = open(argv[1], O_RDONLY);
            if (fd_copy == -1) {
                std::cerr << "Error opening file " << argv[1] << std::endl;
                status = ErrorCode::OPEN_ERROR;
                break;
            }
            switch (file_status)
            {
            case ErrorCode::FILE_NOT_ACCESS:
                std::cerr << "File not access, canceling coping...\n";
                status = ErrorCode::FILE_NOT_ACCESS;
                close(fd_copy);
                return static_cast<int>(status);
            case ErrorCode::FILE_NOT_EXISTS:
                break;
            case ErrorCode::UNKNOWN_ERROR:
                std::cerr << "Unknown error... Canceling coping\n";
                status = ErrorCode::UNKNOWN_ERROR;
                close(fd_copy);
                return static_cast<int>(status);
            case ErrorCode::FILE_EXISTS:
                break;
            }

            struct stat src_info{};
            struct stat dst_info{};

            const char* source_path = argv[1];
            const char* destination_path = argv[2];

            fstat(fd_copy, &src_info);
            stat(destination_path, &dst_info);

            if (src_info.st_ino == dst_info.st_ino && src_info.st_dev == dst_info.st_dev)
            {
                std::cerr << "Is same source file... Try again :)\n";
                status = ErrorCode::IS_SAME_FILE;
                close(fd_copy);
                break;
            }

            if (file_status == ErrorCode::FILE_EXISTS)
            {
                std::cout << "Are you sure you want to overwrite the file? y/N: ";
                std::string input;
                std::getline(std::cin, input);
                if (input != "y" && input != "Y" )
                {
                    std::cout << "Canceled operation\n";
                    status = ErrorCode::FILE_EXISTS;
                    close(fd_copy);
                    break;
                }
            }

            int fd_copied = open(argv[2], O_TRUNC | O_WRONLY | O_CREAT, S_IRUSR | S_IWUSR);
            if (fd_copied == -1)
            {
                std::cerr << "Error opening file " << argv[2] << std::endl;
                status = ErrorCode::OPEN_ERROR;
                close(fd_copy);
                break;
            }

            const uint32_t buffer_size = 65536;
            char buffer[buffer_size];
            ssize_t bytes_read = 0;
            while (true)
            {
                bytes_read = read(fd_copy, buffer, buffer_size);
                if (bytes_read < 0)
                {
                    std::cerr << "Error reading file " << argv[1] << std::endl;
                    status = ErrorCode::READ_ERROR;
                    break;
                }
                if (bytes_read == 0)
                {
                    std::cout << "Successfully copied file " << argv[1] << " to " << argv[2] << std::endl;
                    status = ErrorCode::SUCCESS;
                    break;
                }

                ssize_t writen = 0;
                ssize_t rewritten = writen;
                while (writen < bytes_read)
                {
                    rewritten = write(fd_copied, buffer + writen, bytes_read - writen);
                    if (rewritten <= 0)
                    {
                        std::cerr << "Error writing file " << argv[2] << std::endl;
                        status = ErrorCode::WRITE_ERROR;
                        break;
                    }
                    writen += rewritten;
                }
                if (status == ErrorCode::WRITE_ERROR)
                {
                    break;
                }
            }

            close(fd_copy);
            close(fd_copied);
            break;
        }
    case ErrorCode::ARGUMENT_ERROR:
        std::cerr << "Argument error! Use ./FileCopy a.txt b.txt\n";
        break;
    default:
        std::cerr << "Unknown error! Use ./FileCopy a.txt b.txt\n";

        break;
    }

    return static_cast<int>(status);
}